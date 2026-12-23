import base64
import io
import json
import struct
import subprocess
import tempfile
import zipfile
from pathlib import Path
from xml.etree import ElementTree

from PIL import Image


ROOT = Path(__file__).resolve().parent
EDGE = Path('C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe')
STYLES = {'cosmos': '星轨', 'paper': '原色'}
LABELS = {
    'computer': '电脑', 'display': '电视', 'tablet': '平板', 'add': '添加屏幕',
    'connect': '连接', 'disconnect': '断开', 'arrange': '调整位置', 'swap': '交换',
    'expand': '全屏', 'collapse': '退出全屏', 'refresh': '重新查找', 'help': '帮助',
}


def svg(body, width=128, height=128, label='无线扩展屏'):
    return f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}" role="img" aria-label="{label}">\n{body}\n</svg>\n'


def gradient(name, stops, direction='x1="0" y1="0" x2=".88" y2="1"'):
    colors = ''.join(f'<stop offset="{step}" stop-color="{color}"/>' for step, color in stops)
    return f'<linearGradient id="{name}" {direction}>{colors}</linearGradient>'


BACK = 'M10 46Q10 35 21 32L67 18Q79 14.5 79 27V68Q79 79 68 82L22 96Q10 99.5 10 87Z'
FRONT = 'M48 65Q48 54 59 51L106 37Q118 33.5 118 46V87Q118 98 107 101L60 115Q48 118.5 48 106Z'
SPARK = 'M102 5C104.4 16.5 106.5 18.6 118 21C106.5 23.4 104.4 25.5 102 37C99.6 25.5 97.5 23.4 86 21C97.5 18.6 99.6 16.5 102 5Z'
INK = 'M23 18H75Q90 18 90 33V38H59Q37 38 37 60V61H59V50Q59 47 61.5 49L83 67.5Q86 70 83 72.5L61.5 91Q59 93 59 90V79H23Q8 79 8 64V33Q8 18 23 18Z'
ORANGE = 'M74 45H105Q120 45 120 60V95Q120 110 105 110H59Q44 110 44 95V86H52V91Q52 98 57 100Q62 101 67 96L90 76Q97 70 90 64L68 45Z'


def orbit(simple=False, mono=None, light=False):
    if mono:
        return f'<g fill="{mono}"><path d="M10 46Q10 35 21 32L67 18Q79 14 79 27V38L56 45Q41 49 41 65V90L22 96Q10 100 10 87Z"/><path d="{FRONT}"/><path d="{SPARK}"/></g>'
    if simple:
        return '''<path fill="#9389ff" d="M7 44Q7 32 19 29L67 14Q78 11 78 23V37L54 44Q39 48 39 64V90L19 96Q7 99 7 87Z"/>
<path fill="#4ff6dc" d="M47 66Q47 55 58 52L108 37Q121 33 121 47V88Q121 99 110 102L60 117Q47 121 47 108Z"/>
<path fill="#f5ffff" d="M105 2Q108 16 122 19Q108 22 105 36Q102 22 88 19Q102 16 105 2Z"/>'''
    spark_fill = '#068f9f' if light else 'url(#prism)'
    definitions = ''.join([
        gradient('violet', [(0,'#efedff'),(.22,'#a79eff'),(.52,'#7869fb'),(.81,'#4936cd'),(1,'#272a88')]),
        gradient('ice', [(0,'#f6fffc'),(.17,'#a6fff1'),(.45,'#3ae4dc'),(.8,'#00b8cd'),(1,'#087db1')]),
        gradient('prism', [(0,'#defff9'),(1,'#4ffdec')]),
        gradient('trail', [(0,'#938aff'),(.4,'#faf6ff'),(.7,'#e6ffff'),(1,'#138ba4' if light else '#e6ffff')], 'x1="0" y1="1" x2="1" y2="0"'),
        gradient('rim', [(0,'#fff'),(.5,'#e2fff7'),(1,'#0094bc')]),
    ])
    return f'''<defs>{definitions}
<clipPath id="rear"><path d="{BACK}"/></clipPath><clipPath id="fore"><path d="{FRONT}"/></clipPath></defs>
<path d="{BACK}" transform="translate(-1 2)" fill="#514bc5"/>
<path d="{BACK}" fill="url(#violet)" stroke="#c8caff" stroke-width="1.2"/>
<g clip-path="url(#rear)"><path d="M4 85Q39 75 82 24V87L6 109Z" fill="#4332b7" opacity=".28"/>
<path d="M40 65Q40 52 54 48L86 39V86L40 109Z" fill="#23186f" opacity=".43"/></g>
<path d="{FRONT}" transform="translate(-1 2)" fill="#047da6"/>
<path d="{FRONT}" fill="url(#ice)" stroke="url(#rim)" stroke-width="1.3"/>
<g clip-path="url(#fore)"><path d="M40 97Q97 95 125 52V115H40Z" fill="#006cba" opacity=".21"/>
<path d="M44 87Q90 76 123 41L122 26H44Z" fill="url(#prism)" opacity=".23"/>
<path d="M47 66Q47 55 59 52L104 38" stroke="#fff" stroke-width="1.4" fill="none"/></g>
<path d="M10 77C-10 122 64 77 97 28C72 61 26 92 13 91C7 91 7 85 10 77Z" fill="#333c9d" opacity=".36" transform="translate(0 2)"/>
<path d="M10 76C-12 121 62 82 98 27C71 60 26 91 13 90C7 90 7 84 10 76Z" fill="url(#trail)"/>
<path d="{SPARK}" fill="{spark_fill}"/>'''


def paper(simple=False, mono=None, reverse=False):
    coal = mono or ('#fffaf3' if reverse else '#212120')
    orange = mono or ('#ff642c' if reverse else '#fb521b')
    ink = INK if not simple else 'M21 16H76Q90 16 90 30V35H60Q34 35 34 60H56V47L84 70 56 93V80H21Q6 80 6 65V31Q6 16 21 16Z'
    fire = ORANGE if not simple else 'M73 45H107Q122 45 122 60V97Q122 112 107 112H58Q43 112 43 97V90H46V102H60L97 70Z'
    return f'<path fill="{coal}" d="{ink}"/>\n<path fill="{orange}" d="{fire}"/>'


def mark(style, simple=False, mono=None, reverse=False):
    return orbit(simple, mono, not reverse) if style=='cosmos' else paper(simple, mono, reverse)


TILE = 'M64 3C86 3 96 3 105 7Q117 12 121 24C125 34 125 45 125 64S125 94 121 104Q117 116 105 121C96 125 86 125 64 125S32 125 23 121Q11 116 7 104C3 94 3 83 3 64S3 34 7 24Q11 12 23 7C32 3 42 3 64 3Z'


def app(style, simple=False, role=None):
    dark = style=='cosmos'
    tile = [(0,'#283c61'),(.34,'#142343'),(.74,'#09142a'),(1,'#101c37')] if dark else [(0,'#ffffff'),(.5,'#fffefa'),(1,'#f2efe8')]
    edge = [(0,'#5e7899'),(.45,'#243e62'),(1,'#10182c')] if dark else [(0,'#eae7e1'),(.55,'#d7d4cc'),(1,'#bcb8b1')]
    defs = gradient('tile',tile)+gradient('edge',edge)
    shine = ''
    if dark and not simple:
        defs += '''<radialGradient id="glint"><stop stop-color="#664eff" stop-opacity=".47"/><stop offset="1" stop-color="#594cff" stop-opacity="0"/></radialGradient>
<radialGradient id="bloom"><stop stop-color="#00eee3" stop-opacity=".24"/><stop offset="1" stop-color="#00eee3" stop-opacity="0"/></radialGradient>'''
        shine = '<ellipse cx="49" cy="56" rx="46" ry="52" fill="url(#glint)"/><ellipse cx="76" cy="80" rx="49" ry="45" fill="url(#bloom)"/>'
    scale = .86 if simple else (.837 if dark else .795)
    if role:
        scale = .697 if not simple else .72
    shift = 64-64*scale-(6 if role else 0)
    art = f'<g transform="translate({shift:.2f} {shift:.2f}) scale({scale})">{mark(style,simple,reverse=dark)}</g>'
    badge = ''
    if role:
        bg = ('#97ffeb' if dark else '#ff5922') if role=='computer' else ('#b6aeff' if dark else '#212120')
        fg = '#0a1932' if dark else '#fff'
        symbol = ('M89 106L106 89M90 89H106V105' if role=='computer' else 'M106 89L89 106M89 90V106H105')
        border = '#0a1630' if dark else '#fffdf9'
        size = 1.28 if simple else 1
        badge = f'<g transform="translate(98 98) scale({size}) translate(-98 -98)"><circle cx="98" cy="98" r="23" fill="{bg}" stroke="{border}" stroke-width="3.5"/><path d="{symbol}" fill="none" stroke="{fg}" stroke-linecap="round" stroke-linejoin="round" stroke-width="6"/></g>'
    return f'<defs>{defs}</defs><path d="{TILE}" fill="url(#tile)" stroke="url(#edge)" stroke-width="1.5"/>{shine}{art}{badge}'


GLYPHS = [
    'M7 7H40M4 21H44M22 8C22 26 17 36 4 43M26 22V37Q26 42 31 42H39Q44 42 44 34',
    'M13 4L5 19H15M19 13L5 32L18 29M4 42L18 38M22 15L43 11M21 26L44 22M28 4Q29 36 40 43Q43 45 44 36M36 5L39 7M41 28Q36 37 22 43',
    'M4 14H18M11 4V40Q11 44 6 43M4 31L18 25M30 4L33 10M44 13H23V25Q23 36 18 43',
    'M4 42Q8 36 8 24V6H41V15H9M14 23H41M10 31H44M20 17V29M34 17V29M16 32V44L25 41M28 32Q34 41 44 44M40 33L36 37',
    'M4 42Q8 36 8 24V6H41V15H9M18 19L21 24M37 19L34 24M13 25H43M12 34H44M22 26V33Q22 40 15 44M35 26V44',
]


def lockup(style, reverse):
    dark = style=='cosmos'
    tone = ('#f3f8ff' if dark else '#fffaf4') if reverse else ('#141e36' if dark else '#212120')
    weight = 3.95 if dark else 4.65
    caps = 'round' if dark else 'square'
    spacing = 56 if dark else 53
    letters = ''.join(f'<path transform="translate({index*spacing} 0)" d="{path}"/>' for index,path in enumerate(GLYPHS))
    return svg(f'<g transform="translate(0 0) scale(.75)">{mark(style,reverse=reverse)}</g><g transform="translate(110 24)" stroke="{tone}" stroke-width="{weight}" stroke-linecap="{caps}" stroke-linejoin="round" fill="none">{letters}</g>', 110+4*spacing+52, 96)


LINE_ART = {
    'computer': ('M4 16V6Q4 4 6 4H18Q20 4 20 6V16M2 19H22', 'M9 16H15'),
    'display': ('M4.5 4H19.5Q22 4 22 6.5V14Q22 16.5 19.5 16.5H4.5Q2 16.5 2 14V6.5Q2 4 4.5 4Z', 'M12 17V20.5M8 20.5H16'),
    'tablet': ('M7 2H17Q19.5 2 19.5 4.5V19.5Q19.5 22 17 22H7Q4.5 22 4.5 19.5V4.5Q4.5 2 7 2Z','M10 18.5H14'),
    'add': ('M20.5 10V6.5Q20.5 4 18 4H5Q2.5 4 2.5 6.5V15Q2.5 17.5 5 17.5H10','M17 13V21M13 17H21'),
    'connect': ('M10.7 16.2L8.8 18.1A3.5 3.5 0 0 1 3.9 13.2L7.2 9.9A3.5 3.5 0 0 1 12.1 9.9M13.3 7.8L15.2 5.9A3.5 3.5 0 0 1 20.1 10.8L16.8 14.1A3.5 3.5 0 0 1 11.9 14.1','M9 15L15 9'),
    'disconnect': ('M7.5 11L4 14.5A4 4 0 0 0 9.5 20L13 16.5M11 7.5L14.5 4A4 4 0 0 1 20 9.5L16.5 13','M4 4L7 7M17 17L20 20'),
    'arrange': ('M2 6Q2 4 4 4H11Q13 4 13 6V15Q13 17 11 17H4Q2 17 2 15Z','M16.5 8H20Q22 8 22 10V18Q22 20 20 20H13'),
    'swap': ('M3 8H20L16 4','M21 16H4L8 20'),
    'expand': ('M4 10V5Q4 4 5 4H10M14 20H19Q20 20 20 19V14','M14 4H19Q20 4 20 5V10M4 14V19Q4 20 5 20H10'),
    'collapse': ('M4 10H9Q10 10 10 9V4M20 14H15Q14 14 14 15V20','M14 4V9Q14 10 15 10H20M4 14H9Q10 14 10 15V20'),
    'refresh': ('M20.5 10A8.5 8.5 0 0 0 6 6L3.5 9M3.5 14A8.5 8.5 0 0 0 18 18L20.5 15','M3.5 4V9H8.5M20.5 20V15H15.5'),
    'help': ('M21.5 12A9.5 9.5 0 1 1 2.5 12A9.5 9.5 0 1 1 21.5 12Z','M9.4 9A2.7 2.7 0 1 1 13.6 11.4Q12 12.4 12 13.4M12 16.8V17'),
}


def pictogram(style, name):
    dark = style=='cosmos'
    main,accent=LINE_ART[name]
    base = '#d2deff' if dark else '#252524'
    spot = '#63f8df' if dark else '#f0511a'
    weight = 1.75 if dark else 2.4
    if not dark and name in ('computer','display','tablet','add','arrange','help'):
        return svg({
            'computer':f'<rect x="3.5" y="3.5" width="17" height="13" rx="2.5" fill="{base}"/><path fill="{spot}" d="M1 18H23Q23 21 20 21H4Q1 21 1 18Z"/>',
            'display':f'<rect x="1.5" y="3" width="21" height="14" rx="3" fill="{base}"/><rect x="6.5" y="19" width="11" height="2.5" rx="1.25" fill="{spot}"/>',
            'tablet':f'<path fill-rule="evenodd" fill="{base}" d="M7 1H17Q20 1 20 4V20Q20 23 17 23H7Q4 23 4 20V4Q4 1 7 1ZM8 16V20.5H16V16Z"/><path d="M9 18H15" stroke="{spot}" stroke-width="2" stroke-linecap="round"/>',
            'add':f'<path fill="{base}" d="M4 3H18Q21 3 21 6V10H17Q10 10 10 17V18H4Q1 18 1 15V6Q1 3 4 3Z"/><path d="M17 12V22M12 17H22" stroke="{spot}" stroke-width="2.8" stroke-linecap="round"/>',
            'arrange':f'<rect x="1" y="3" width="13" height="14" rx="2.6" fill="{base}"/><path fill="{spot}" d="M16 8H20Q23 8 23 11V18Q23 21 20 21H12Q9 21 9 19H12Q16 19 16 15Z"/>',
            'help':f'<circle cx="12" cy="12" r="10.5" fill="{base}"/><path stroke="white" fill="none" stroke-linecap="round" stroke-width="2.2" d="M9.4 9A2.7 2.7 0 1 1 13.6 11.4Q12 12.4 12 13.4"/><circle cx="12" cy="17" r="1.4" fill="#ff6931"/>',
        }[name],24,24,LABELS[name])
    return svg(f'<g fill="none" stroke-linecap="round" stroke-linejoin="round" stroke-width="{weight}"><path stroke="{base}" d="{main}"/><path stroke="{spot}" d="{accent}"/></g>',24,24,LABELS[name])


def uri(data):
    return 'data:image/svg+xml;base64,'+base64.b64encode(data.encode()).decode()


def snapshot(source, target, width, height, profile, scale=1, scene=''):
    command=[str(EDGE),'--headless=new','--no-first-run','--disable-gpu','--hide-scrollbars',
             '--disable-extensions','--disable-background-networking','--default-background-color=00000000',
             f'--user-data-dir={profile}',f'--window-size={width},{height}',f'--force-device-scale-factor={scale}',
             f'--screenshot={target}',source.as_uri()+scene]
    subprocess.run(command,check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,timeout=50)
    with Image.open(target) as image:
        assert image.size==(width*scale,height*scale)
        return image.convert('RGBA')


def pack_ico(large, small, path):
    sizes=[16,20,24,32,40,48,64,96,128,256]
    header=struct.pack('<HHH',0,1,len(sizes))
    data=bytearray()
    for size in sizes:
        image=(small if size<=32 else large).resize((size,size),Image.Resampling.LANCZOS)
        buffer=io.BytesIO()
        image.save(buffer,format='PNG')
        frame=buffer.getvalue()
        header+=struct.pack('<BBBBHHII',size%256,size%256,0,0,1,32,len(frame),6+16*len(sizes)+len(data))
        data.extend(frame)
    path.write_bytes(header+data)
    with Image.open(path) as icon:
        assert sorted(icon.ico.sizes())==[(size,size) for size in sizes]
        for size in sizes:
            icon.ico.getimage((size,size)).load()


def produce(style, work):
    folder=ROOT/style
    (folder/'icons').mkdir(exist_ok=True,parents=True)
    images={'mark':svg(mark(style,reverse=style=='cosmos')), 'app':svg(app(style)), 'mono-dark':svg(mark(style,mono='#1b1f27')),
            'mono-white':svg(mark(style,mono='#ffffff')), 'logo-light':lockup(style,False), 'logo-dark':lockup(style,True)}
    for role in ('computer','display'):
        images[role]=svg(app(style,role=role))
    for name in ('app','computer','display'):
        images[name+'-small']=svg(app(style,True,None if name=='app' else name))
    for name in LABELS:
        images['icons/'+name]=pictogram(style,name)
    boxes={'mark':(0,0,1024,1024),'app':(1024,0,1024,1024)}
    for index,name in enumerate(('mono-dark','mono-white','computer','display','app-small','computer-small','display-small')):
        boxes[name]=(index%4*512,1024+index//4*512,512,512)
    for index,name in enumerate(('logo-light','logo-dark')):
        boxes[name]=(0,2048+index*480,int(ElementTree.fromstring(images[name]).get('width'))*5,480)
    for index,name in enumerate(LABELS):
        boxes['icons/'+name]=(index*160,3008,144,144)
    images['mark-alt']=svg(mark(style,reverse=style=='paper'))
    boxes['mark-alt']=(1536,1536,512,512)
    tags=[]
    for name,data in images.items():
        ElementTree.fromstring(data)
        (folder/(name+'.svg')).write_text(data,encoding='utf-8')
        left,top,width,height=boxes[name]
        tags.append(f'<img src="{uri(data)}" style="position:absolute;left:{left}px;top:{top}px;width:{width}px;height:{height}px">')
    source=work/'sheet.html'
    source.write_text('<!doctype html><body style="margin:0">'+''.join(tags),encoding='utf-8')
    atlas=snapshot(source,work/(style+'.png'),2048,3160,work/'profile')
    results={}
    for name,(left,top,width,height) in boxes.items():
        image=atlas.crop((left,top,left+width,top+height))
        assert image.getbbox() and image.getextrema()[3]==(0,255),name
        results[name]=image
        if not name.endswith('-small'):
            image.save(folder/(name+'.png'))
    for name in ('app','computer','display'):
        pack_ico(results[name],results[name+'-small'],folder/(name+'.ico'))
    return images


def crop_view(style,wall):
    picture=ROOT.parent/'flows'/(style+('-07-live.png' if wall else '-02-find.png'))
    with Image.open(picture) as scene:
        trimmed=scene.crop((0,170 if wall else 112,1792,1120)).convert('RGB')
        trimmed.thumbnail((1230,780),Image.Resampling.LANCZOS)
        data=io.BytesIO()
        trimmed.save(data,'JPEG',quality=88,subsampling=0,optimize=True)
    return 'data:image/jpeg;base64,'+base64.b64encode(data.getvalue()).decode()


def preview(assets,work):
    template=(ROOT/'identity.template.html').read_text(encoding='utf-8')
    pool={}
    for style,files in assets.items():
        pool[style]={name:uri(source) for name,source in files.items()}
        pool[style].update(wall=crop_view(style,True),view=crop_view(style,False))
    source=ROOT/'brand-gallery.html'
    source.write_text(template.replace('__ASSET_MAP__',json.dumps(pool)).replace('__LABELS__',json.dumps(LABELS,ensure_ascii=False)),encoding='utf-8')
    assert source.stat().st_size<1000000
    for style in STYLES:
        for mode in ('brand','desktop','size'):
            target=ROOT/style/(mode+'-preview.png')
            snapshot(source,target,940,516,work/'profile',2,'#'+style+'-'+mode)


def packages():
    for style in STYLES:
        path=ROOT/(style+'-identity.zip')
        with zipfile.ZipFile(path,'w',compression=zipfile.ZIP_DEFLATED) as bundle:
            for asset in sorted((ROOT/style).rglob('*')):
                if asset.suffix in {'.svg','.ico','.png'}:
                    bundle.write(asset,asset.relative_to(ROOT))
        with zipfile.ZipFile(path) as bundle:
            assert bundle.testzip() is None
            print(path.name,len(bundle.namelist()),'files',path.stat().st_size,'bytes')


if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='ed-brand-',ignore_cleanup_errors=True) as directory:
        work=Path(directory)
        assets={style:produce(style,work) for style in STYLES}
        preview(assets,work)
        packages()
