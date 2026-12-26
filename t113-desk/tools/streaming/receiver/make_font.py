from pathlib import Path
import re,zlib,sys
from PIL import Image,ImageFont,ImageDraw
here=Path(__file__).resolve().parent
font_path=Path(sys.argv[1])
font_index=int(sys.argv[2]) if len(sys.argv)>2 else (2 if font_path.suffix.lower()=='.ttc' else 0)
font=ImageFont.truetype(str(font_path),46,index=font_index)
text=(here/'ui.inc').read_text(encoding='utf-8')
chars=sorted(set("".join(chr(i) for i in range(32,127))+"".join(c for c in text if ord(c)>126)))
data=bytearray();adv=[]
for c in chars:
    im=Image.new('L',(54,64));ImageDraw.Draw(im).text((1,-1),c,font=font,fill=255)
    data.extend((v+8)//17 for v in im.tobytes())
    adv.append(round(font.getlength(c)) if hasattr(font,'getlength') else font.getsize(c)[0])
packed=zlib.compress(bytes(data),9)
def arr(values):return ','.join(map(str,values))
(here/'font_blob.h').write_text('#define FONT_COUNT %d\n#define FONT_W 54\n#define FONT_H 64\n'%len(chars)+'static const unsigned font_codes[]={'+arr(map(ord,chars))+'};\nstatic const unsigned char font_advances[]={'+arr(adv)+'};\nstatic const unsigned char font_zip[]={'+arr(packed)+'};\n')
print('font glyphs',len(chars),'bytes',len(packed))

