"""Make a VLW smooth font (the format LovyanGFX loads) from a TTF file.

  pip install freetype-py
  python3 tools/make_vlw.py NotoSans-Bold.ttf 23 data/ui_font_l.vlw "$(python3 -c \
    'import struct;d=open("data/ui_font.vlw","rb").read();n=struct.unpack(">i",d[:4])[0];\
print(",".join(str(struct.unpack(">i",d[24+i*28:28+i*28])[0]) for i in range(n)))')"

Arguments: font file, pixel size, output file, optional comma-separated list
of character codes (default: printable ASCII), optional size to record in
the header. Ascent and descent follow Processing's createFont (heights of
'd' and 'p'), like the original ui_font.vlw.
"""
import struct, sys, freetype
ttf, size, out = sys.argv[1], int(sys.argv[2]), sys.argv[3]
codes = sys.argv[4] if len(sys.argv) > 4 else None
face = freetype.Face(ttf)
face.set_pixel_sizes(0, size)
ref_codes = [int(c) for c in codes.split(',')] if codes else list(range(33,127))+[32]
glyphs=[]; bms=[]
for cp in ref_codes:
    face.load_char(chr(cp), freetype.FT_LOAD_RENDER | freetype.FT_LOAD_TARGET_LIGHT)
    g=face.glyph; b=g.bitmap
    w,h=b.width,b.rows
    data=bytes(b.buffer) if w*h else b''
    # rows may be padded (pitch)
    if w*h and b.pitch!=w:
        data=b''.join(bytes(b.buffer[r*b.pitch:r*b.pitch+w]) for r in range(h))
    adv=(g.advance.x+32)>>6
    glyphs.append((cp,h,w,adv,g.bitmap_top,g.bitmap_left,0)); bms.append(data)
# Like Processing's createFont: ascent = height of 'd', descent = depth of 'p'.
face.load_char('d'); asc=face.glyph.bitmap_top
face.load_char('p'); desc=face.glyph.bitmap.rows-face.glyph.bitmap_top
name=b'Noto Sans Bold'; ps=b'NotoSans-Bold'
with open(out,'wb') as f:
    f.write(struct.pack('>6i',len(glyphs),11,int(sys.argv[5]) if len(sys.argv)>5 else size,0,asc,desc))
    for g in glyphs: f.write(struct.pack('>7i',*g))
    for d in bms: f.write(d)
    f.write(struct.pack('>H',len(name))+name+struct.pack('>H',len(ps))+ps+b'\x01')
print(out, len(glyphs), 'asc',asc,'desc',desc)
