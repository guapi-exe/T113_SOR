"""Pin Lucide SVGs and compile their round strokes into small, antialiased A8 masks.

The device stores small 64 x 64 alpha masks, with no SVG parser or PNG decoder.
Source SVGs, provenance and the full upstream license ship with the release.
"""
from pathlib import Path
import json, math, hashlib, re, shutil, subprocess
from xml.etree import ElementTree as ET
from fontTools.pens.basePen import BasePen
from fontTools.svgLib.path import parse_path
from PIL import Image, ImageDraw

ROOT=Path(__file__).resolve().parents[1]
NAMES=('monitor','copy','wifi','sun','volume-2','moon','settings','x',
       'chevron-left','clock','hourglass','timer','alarm-clock','cpu',
       'memory-stick','thermometer','activity','network','file-text','square-check',
       'timer-reset','minus','plus','circle-play','fan','arrow-down','arrow-up',
       'map-pin','chevron-right','chevron-down','refresh-cw','wind','droplet','waves','thermometer-sun','cloud','cloud-sun','cloud-moon','cloud-rain','cloud-snow','cloud-fog','cloud-lightning','cloud-rain-wind','sunrise','sunset','gauge','eye','search','check','delete','locate-fixed','umbrella','navigation-2',
       'pause','list','layout-grid','maximize','minimize','volume-x','gamepad-2','library','play','heart','info','history','trophy','shuffle','music','skip-back','skip-forward','disc-3','repeat','repeat-1',
       'battery','battery-charging','battery-warning',
       'github','git-merge','git-pull-request','git-commit-horizontal','git-branch','git-fork','star','book-marked','circle-dot','message-square','package','server','hard-drive','lightbulb','house','plug','door-open','pin','layers','bell','power','calendar-days','circle-alert','wifi-off')
SIZE,OVERSAMPLE=64,8
SCALE=SIZE*OVERSAMPLE/24
OUT=ROOT/'assets/icons/lucide'

class StrokePen(BasePen):
    def __init__(self):
        super().__init__(None);self.paths=[];self.points=[]
    def _moveTo(self,p):
        if self.points:self.paths.append(self.points)
        self.points=[p]
    def _lineTo(self,p):self.points.append(p)
    def _curveToOne(self,a,b,c):
        p=self._getCurrentPoint()
        length=sum(math.dist(u,v) for u,v in ((p,a),(a,b),(b,c)))
        for i in range(1,max(8,math.ceil(length*5))+1):
            t=i/max(8,math.ceil(length*5));u=1-t
            self.points.append(tuple(u**3*p[k]+3*u*u*t*a[k]+3*u*t*t*b[k]+t**3*c[k] for k in (0,1)))
    def _qCurveToOne(self,a,b):
        p=self._getCurrentPoint()
        for i in range(1,65):
            t=i/64;u=1-t
            self.points.append(tuple(u*u*p[k]+2*u*t*a[k]+t*t*b[k] for k in (0,1)))
    def _closePath(self):
        if self.points:self.points.append(self.points[0]);self.paths.append(self.points);self.points=[]
    def _endPath(self):
        if self.points:self.paths.append(self.points);self.points=[]

def raster(svg):
    pen=StrokePen()
    for e in ET.fromstring(svg):
        tag=e.tag.rsplit('}',1)[-1];a=e.attrib
        if tag=='path':parse_path(a['d'],pen);pen.endPath()
        elif tag=='line':pen.moveTo((float(a['x1']),float(a['y1'])));pen.lineTo((float(a['x2']),float(a['y2'])));pen.endPath()
        elif tag in ('polyline','polygon'):
            coords=[float(v) for v in re.split(r'[\s,]+',a['points'].strip())]
            assert len(coords)>=4 and len(coords)%2==0
            points=list(zip(coords[::2],coords[1::2]))
            if tag=='polygon':points.append(points[0])
            pen.paths.append(points)
        elif tag=='circle':
            x,y,r=map(float,(a['cx'],a['cy'],a['r']))
            pen.paths.append([(x+r*math.cos(i*math.tau/192),y+r*math.sin(i*math.tau/192)) for i in range(193)])
        elif tag=='rect':
            x,y,w,h,r=[float(a.get(k,'0')) for k in ('x','y','width','height','rx')]
            d=f'M {x+r} {y} H {x+w-r} Q {x+w} {y} {x+w} {y+r} V {y+h-r} Q {x+w} {y+h} {x+w-r} {y+h} H {x+r} Q {x} {y+h} {x} {y+h-r} V {y+r} Q {x} {y} {x+r} {y} Z'
            # A rounded SVG rectangle has circular, not quadratic, corner arcs.
            if r:d=f'M {x+r} {y} H {x+w-r} A {r} {r} 0 0 1 {x+w} {y+r} V {y+h-r} A {r} {r} 0 0 1 {x+w-r} {y+h} H {x+r} A {r} {r} 0 0 1 {x} {y+h-r} V {y+r} A {r} {r} 0 0 1 {x+r} {y} Z'
            parse_path(d,pen);pen.endPath()
        else:raise ValueError('Unsupported SVG primitive: '+tag)
    high=Image.new('L',(SIZE*OVERSAMPLE,SIZE*OVERSAMPLE),0);draw=ImageDraw.Draw(high)
    stroke=round(2*SCALE);radius=stroke/2
    for path in pen.paths:
        points=[(x*SCALE,y*SCALE) for x,y in path]
        if len(points)>1:draw.line(points,fill=255,width=stroke,joint='curve')
        # Round caps and joins, matching the upstream SVG stroke contract.
        for x,y in points:draw.ellipse((x-radius,y-radius,x+radius,y+radius),fill=255)
    return high.resize((SIZE,SIZE),Image.Resampling.LANCZOS)

def main():
    OUT.mkdir(parents=True,exist_ok=True)
    package=ROOT/'desktop/node_modules/lucide-react'
    version=json.loads((package/'package.json').read_text())['version']
    js='''const fs=require('fs'),vm=require('vm');let out={};for(const n of JSON.parse(process.argv[1])){const s=fs.readFileSync(process.argv[2]+'/dist/esm/icons/'+n+'.js','utf8');const a=s.match(/createLucideIcon\([^,]+,\s*(\[[\s\S]*?)\);/);if(!a)throw Error(n);out[n]=vm.runInNewContext(a[1],Object.create(null));}process.stdout.write(JSON.stringify(out));'''
    entries=json.loads(subprocess.check_output(['node','-e',js,json.dumps(NAMES),str(package)],text=True))
    # Original DSC graphics adapter symbol, in the same 24px stroke grid.
    entries['gpu']=[('path',{'d':'M2 3v18M2 6h18a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H2M6 18v2h6v-2M5 10h2M5 14h2'}),('circle',{'cx':15,'cy':12,'r':3.5})]
    # Keep the FDM icon aligned with desktop/src/Printer3D.ts.
    entries['printer-3d']=[('path',{'d':'M4 18V4a2 2 0 0 1 2-2h12a2 2 0 0 1 2 2v14'}),
        ('path',{'d':'M4 7h5m6 0h5M9 5.5h6V9l-3 2.5L9 9z'}),('path',{'d':'M8 18v-3.5h8V18'}),
        ('rect',{'x':2,'y':18,'width':20,'height':4,'rx':1.4})]
    names=(*NAMES,'gpu','printer-3d')
    header=['/* Generated by tools/build_native_icons.py; Lucide '+version+' (ISC / Feather MIT). */','#ifndef DSC_ICONS_H','#define DSC_ICONS_H','#include "lvgl.h"','#include <string.h>']
    metadata=[]
    preview=Image.new('RGB',(6*142,math.ceil(len(names)/6)*132),'#232327')
    for i,name in enumerate(names):
        root=ET.Element('svg',{'xmlns':'http://www.w3.org/2000/svg','viewBox':'0 0 24 24','fill':'none','stroke':'currentColor','stroke-width':'2','stroke-linecap':'round','stroke-linejoin':'round'})
        for kind,attrs in entries[name]:ET.SubElement(root,kind,{k:str(v) for k,v in attrs.items() if k!='key'})
        svg=ET.tostring(root,encoding='unicode')+'\n';(OUT/(name+'.svg')).write_text(svg,encoding='utf8')
        mask=raster(svg);data=mask.tobytes();key=name.replace('-','_')
        assert len(data)==4096 and len(set(data))>4 and mask.getbbox(),name
        header.append('static const uint8_t dsc_icon_'+key+'_pixels[4096]={\n'+',\n'.join(','.join(map(str,data[j:j+32])) for j in range(0,len(data),32))+'\n};')
        header.append('static const lv_img_dsc_t dsc_icon_'+key+'={.header={.cf=LV_IMG_CF_ALPHA_8BIT,.w=64,.h=64},.data_size=4096,.data=dsc_icon_'+key+'_pixels};')
        metadata.append({'name':name,**({'source':'DSC'} if name in ('gpu','printer-3d') else {}),'svgSha256':hashlib.sha256(svg.encode()).hexdigest(),'alphaSha256':hashlib.sha256(data).hexdigest()})
        px,py=(i%6)*142,(i//6)*132
        preview.paste(Image.new('RGB',(64,64),'#F4F4F5'),(px+39,py+16),mask)
        ImageDraw.Draw(preview).text((px+12,py+97),name,fill='#A4A4A7')
    header.append('static const lv_img_dsc_t *desk_icon_image(const char *name){')
    header.extend('if(!strcmp(name,"'+name+'"))return &dsc_icon_'+name.replace('-','_')+';' for name in names)
    header+=['return NULL;}','#endif','']
    (ROOT/'device/include/desk_icons.h').write_text('\n'.join(header),encoding='utf8')
    shutil.copy2(package/'LICENSE',OUT/'LICENSE.txt')
    (OUT/'provenance.json').write_text(json.dumps({'source':'https://github.com/lucide-icons/lucide','package':'lucide-react','version':version,'strokeWidth':2,'canvas':24,'maskSize':SIZE,'oversample':OVERSAMPLE,'icons':metadata},indent=2)+'\n')
    p=ROOT.parent/'output/dsc-native-icons';p.mkdir(parents=True,exist_ok=True);preview.save(p/'standard-icons.png')
    print('Exported',len(names),'standard SVGs and',len(names)*SIZE*SIZE,'bytes of antialiased masks')
if __name__=='__main__':main()
