#!/usr/bin/env python3
"""ATS Mini Open supplementary corpus downloader, v3. Python 3.9+ / FFmpeg.
Default: fetch additional samples, extract archives, convert compressed audio to
PCM16 mono 12000 Hz WAV. Originals are never overwritten. No Git operations.
Use --local-only to process existing files without network; --native-rate to
retain the source rate in derived WAV; --normalize-wav to also resample WAV.
Public source provenance is not proof of correct mode or successful decoding.
"""
import argparse
import datetime as dt
import hashlib
import html.parser
import json
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile
import urllib.parse as up
import urllib.request as ur
import wave
import zipfile

UA = 'Mozilla/5.0 (compatible; ATS-Mini-Open regression corpus/3.0)'
MAX_FILE = 512 * 1024**2
MAX_ARCHIVE = 2 * 1024**3
AUDIO = {'.mp3', '.flac', '.ogg', '.opus', '.m4a', '.aac', '.wav'}
EXTRA = {'.txt', '.json', '.csv', '.md', '.png', '.jpg', '.jpeg', '.bmp', '.gif'}
ESSEX = 'https://www.essexham.co.uk/sstv-the-basics/'
ISS = 'https://spacecomms.wordpress.com/iss-sstv-audio-recordings/'
FAX = 'https://www.2bsailing.ca/info/Weatherfax_and_shortwave_radio.php'
BARTG = 'https://bartg.org.uk/mode-samples/'
# (relative destination, direct URL, provenance, source page)
SOURCES = []
for mode, suffix in [('Martin_M2','martin2'), ('Scottie_S2','scottie2')]:
    for i in (1, 2):
        name = f'sstv-essexham-image{i:02d}-{suffix}.mp3'
        SOURCES.append((f'SSTV/{mode}/{name}', 'https://www.essexham.co.uk/audio/'+name, 'reference_RF_unconfirmed', ESSEX))
SOURCES += [
 ('SSTV/Robot_36/robot36.wav','https://sstv.org.uk/samples/first-decode/robot36.wav','synthetic_reference','https://sstv.org.uk/receive/first-decode/'),
 ('SSTV/Scottie_S1/13204kHz_AF-USB.mp3','http://gabucino.hu/tmp/13204kHz_AF-USB.mp3','reported_off_air_unverified_mode','https://www.sigidwiki.com/wiki/Slow-Scan_Television_(SSTV)'),
 ('SSTV/ISS/ISS_SSTV_Audio_Recordings_Space_Comms_KG4AKV_wav.zip','https://www.dropbox.com/scl/fi/a87itdrqsdt0fvs7mlsya/ISS_SSTV_Audio_Recordings_Space_Comms_KG4AKV_wav.zip?rlkey=u2xbkth8ueuw80xw0ynz22l6k&dl=1','reported_off_air_PD180_first_five_PD120_last_two',ISS),
 ('WEFAX/48HrWindWave_Valid201302011200.wav','https://www.2bsailing.ca/info/wefax/48HrWindWave_Valid201302011200.wav','reported_off_air_NOAA',FAX),
 ('WEFAX/48HrSurface_Valid201302011200.wav','https://www.2bsailing.ca/info/wefax/48HrSurface_Valid201302011200.wav','reported_off_air_NOAA',FAX),
 ('PSK31/bartg_psk31.mp3','https://drive.google.com/uc?export=download&id=1KuP3n4x5Tm5FA3CN3H7gKAR1U-XdECkT','reference_RF_unconfirmed',BARTG),
 ('PSK125/bartg_psk125.mp3','https://drive.google.com/uc?export=download&id=1ixxPLaM17YZIreZth8IeAr0lrmc773Rr','reference_RF_unconfirmed',BARTG),
]
SSTV_PAGES = {'Martin_M1':'martin-m1','Martin_M2':'martin-m2','Scottie_S1':'scottie-s1','Scottie_S2':'scottie-s2','Robot_36':'robot-r36','Robot_72':'robot-r72','PD120':'pd-pd120','PD180':'pd-pd180','PD290':'pd-pd290'}
MANUAL = {
 'PSK31_real':'https://freesound.org/people/kb7clx/sounds/242994/',
 'PSK125_real':BARTG, 'FT2_real':'https://ce3tsk.com/download/wav/index.html?lang=en',
 'WSPR_more':'https://sourceforge.net/projects/wsjt/files/samples/WSPR/',
 'RTTY_DWD_more':'https://www.sdrangel.org/iq-files/',
 'Robot72_PD290_independent_generator':'https://github.com/colaclanth/sstv/',
 'ISS':ISS, 'WEFAX':FAX, 'CW':'https://www.arrl.org/code-practice-files/',
}

class Links(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True); self.urls=[]; self.anchors=[]; self.anchor=None
    def handle_starttag(self, tag, attrs):
        attrs=dict(attrs)
        for key in ('href','src','data-src'):
            if attrs.get(key): self.urls.append(attrs[key])
        if tag=='a' and attrs.get('href'): self.anchor=[attrs['href'],'']
    def handle_data(self, data):
        if self.anchor is not None: self.anchor[1]+=data
    def handle_endtag(self,tag):
        if tag=='a' and self.anchor is not None:
            self.anchors.append(tuple(self.anchor)); self.anchor=None

def request(url, referer=None):
    if up.urlsplit(url).scheme not in ('http','https'): raise ValueError('Not HTTP(S)')
    headers={'User-Agent':UA,'Accept':'*/*'}
    if referer: headers['Referer']=referer
    return ur.urlopen(ur.Request(url,headers=headers),timeout=45)

def links(url):
    with request(url) as r:
        data=r.read(8*1024**2+1)
        if len(data)>8*1024**2: raise ValueError('Page too large')
        parser=Links(); parser.feed(data.decode('utf-8','replace'))
        return parser, r.geturl()

def sha(path):
    h=hashlib.sha256()
    with path.open('rb') as f:
        for block in iter(lambda:f.read(1024**2),b''): h.update(block)
    return h.hexdigest()

def archive_file(p):
    return p.name.lower().endswith(('.zip','.tar.bz2','.tar.gz','.tgz','.tar'))

def wav_info(p):
    with wave.open(str(p),'rb') as w:
        rate,channels,width,frames=w.getframerate(),w.getnchannels(),w.getsampwidth(),w.getnframes()
        if not frames: raise ValueError('Empty WAV')
        n=sum(len(b) for b in iter(lambda:w.readframes(65536),b''))
        if n!=frames*channels*width: raise ValueError('Truncated WAV')
        return dict(rate=rate,channels=channels,bits=width*8,frames=frames,duration_s=frames/rate)

def inspect(p):
    if p.stat().st_size==0: raise ValueError('Empty file')
    with p.open('rb') as f: head=f.read(4096)
    if re.match(br'\s*(<!doctype html|<html|<head|<body)',head,re.I): raise ValueError('HTML instead of requested file')
    ext=p.suffix.lower(); info={'bytes':p.stat().st_size}
    if ext=='.wav': info.update(wav_info(p))
    elif ext=='.zip':
        with zipfile.ZipFile(p) as z:
            if sum(i.file_size for i in z.infolist())>MAX_ARCHIVE: raise ValueError('Archive size limit')
            bad=z.testzip()
            if bad: raise ValueError('Bad ZIP CRC: '+bad)
            info['members']=len(z.infolist())
    elif archive_file(p):
        with tarfile.open(p,'r:*') as t: info['members']=sum(1 for _ in t)
    elif ext=='.mp3' and not (head.startswith(b'ID3') or (len(head)>=2 and head[0]==255 and head[1]&224==224)): raise ValueError('Invalid MP3 signature')
    elif ext=='.flac' and not head.startswith(b'fLaC'): raise ValueError('Invalid FLAC signature')
    elif ext in ('.ogg','.opus') and not head.startswith(b'OggS'): raise ValueError('Invalid OGG signature')
    elif ext=='.png' and not head.startswith(b'\x89PNG\r\n\x1a\n'): raise ValueError('Invalid PNG')
    elif ext in ('.jpg','.jpeg') and not head.startswith(b'\xff\xd8'): raise ValueError('Invalid JPEG')
    info['sha256']=sha(p); return info

def safe_target(root, relative):
    parts=PurePosixPath(relative.replace('\\','/')).parts
    if not parts or any(x in ('.','..','/') or ':' in x or x.endswith((' ','.')) or re.search(r'[<>"|?*\x00-\x1f]',x) for x in parts): raise ValueError('Unsafe path: '+relative)
    for x in parts:
        if re.match(r'^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(?:\.|$)',x,re.I): raise ValueError('Reserved Windows path')
    result=root.joinpath(*parts)
    if root.resolve() not in result.resolve().parents: raise ValueError('Path escapes root')
    return result

def atomic_copy(stream, target, limit=MAX_FILE, expected=None, validate=False):
    target.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='.ats_tmp_',dir=target.parent) as tmp:
        p=Path(tmp)/target.name
        total=0
        with p.open('wb') as f:
            while True:
                b=stream.read(1024**2)
                if not b: break
                total+=len(b)
                if total>limit: raise ValueError('Size limit exceeded')
                f.write(b)
        if expected is not None and total!=expected: raise ValueError('Incomplete file')
        if validate: inspect(p)
        # Exclusive destination: never replace an existing original.
        with target.open('xb') as f:
            try:
                with p.open('rb') as src: shutil.copyfileobj(src,f)
            except BaseException:
                f.close(); target.unlink(missing_ok=True); raise

def fetch(root, entry):
    relative,url,kind,source=entry
    p=safe_target(root,relative)
    rec=dict(file=relative,url=url,source=source,classification=kind)
    try:
        if not p.exists():
            with request(url,source) as r:
                n=r.headers.get('Content-Length')
                atomic_copy(r,p,expected=int(n) if n and n.isdigit() else None,validate=True)
            rec['status']='downloaded'
        else: rec['status']='existing'
        rec.update(inspect(p))
    except Exception as e: rec.update(status='FAILED',error=str(e))
    print(rec['status'],relative,rec.get('error',''),flush=True)
    return rec

def discover_cw(wpm, count):
    speed=str(wpm).replace('.','-'); page=f'https://www.arrl.org/{speed}-wpm-code-archive'
    parser,base=links(page); pairs={}
    for u in parser.urls:
        url=up.urljoin(base,u); name=up.unquote(Path(up.urlsplit(url).path).name)
        m=re.match(r'(\d{6})_.*\.(mp3|wav|txt)$',name,re.I)
        if not m: continue
        date,ext=m.groups(); pairs.setdefault(date,{})[ext.lower()]=url
    valid=[(d,v) for d,v in pairs.items() if 'txt' in v and ('mp3' in v or 'wav' in v)]
    if not valid: raise ValueError('No matching audio/text pairs')
    out=[]
    # Extra fallback candidates are returned; caller stops after count complete pairs.
    for d,v in valid[:max(5,count*3)]:
        ext='wav' if 'wav' in v else 'mp3'
        prefix=f'CW/W1AW_{wpm}WPM/{d}'
        out.append([(prefix+'.'+ext,v[ext],'practice_RF_path_unconfirmed',page),(prefix+'.txt',v['txt'],'reference_text',page)])
    return out

def discover_sstv(mode, slug):
    page=f'https://sstv.org.uk/docs/modes/detail/{slug}/'; parser,base=links(page)
    out=[]; seen=set()
    for u in parser.urls:
        url=up.urljoin(base,u); ext=Path(up.urlsplit(url).path).suffix.lower()
        if ext not in ('.flac','.wav') or url in seen: continue
        seen.add(url); name=up.unquote(Path(up.urlsplit(url).path).name)
        out.append((f'SSTV/{mode}/testcard_{name}',url,'synthetic_reference',page))
    # Link targets labelled as source/reference/decoded cards and decode report.
    for u,label in parser.anchors:
        url=up.urljoin(base,u); ext=Path(up.urlsplit(url).path).suffix.lower()
        if ext not in ('.png','.jpg','.jpeg','.json') or url in seen: continue
        if not re.search(r'(card|decode|report|reference)',label+' '+u,re.I): continue
        seen.add(url); name=up.unquote(Path(up.urlsplit(url).path).name)
        out.append((f'SSTV/{mode}/reference_{name}',url,'reference_image_or_report',page))
    if not any(Path(e[0]).suffix in ('.flac','.wav') for e in out): raise ValueError('No audio source in page')
    return out

def discover_ia():
    page='https://archive.org/details/WEFAXFile1'
    with request('https://archive.org/metadata/WEFAXFile1') as r: metadata=json.load(r)
    files=[f for f in metadata.get('files',[]) if Path(f.get('name','')).suffix.lower() in AUDIO]
    files.sort(key=lambda f:(f.get('source')!='original',Path(f['name']).suffix.lower() not in ('.wav','.flac')))
    if not files: raise ValueError('No audio in Internet Archive metadata')
    name=files[0]['name']; basename=PurePosixPath(name).name
    return ('WEFAX/New_Orleans/'+basename,'https://archive.org/download/WEFAXFile1/'+up.quote(name,safe='/'),'reported_off_air',page)

def extract(root,p):
    out=p.parent/(p.name.split('.tar')[0] if '.tar' in p.name else p.stem)
    rec=dict(file=str(p.relative_to(root)),output=str(out.relative_to(root)),kind='extract',created=0,existing=0,skipped=0)
    total=0
    def save(name,size,stream):
        nonlocal total
        if name.startswith(('__MACOSX/','._')): rec['skipped']+=1; return
        if Path(name).suffix.lower() not in AUDIO|EXTRA: rec['skipped']+=1; return
        target=safe_target(out,name); total+=size
        if size>MAX_FILE or total>MAX_ARCHIVE: raise ValueError('Extraction size limit')
        if target.exists():
            if target.stat().st_size!=size: raise ValueError('Existing member differs: '+str(target))
            rec['existing']+=1; return
        atomic_copy(stream,target,expected=size); rec['created']+=1
    try:
        if out.is_symlink() or root.resolve() not in out.resolve().parents: raise ValueError('Unsafe extraction directory')
        if p.suffix.lower()=='.zip':
            with zipfile.ZipFile(p) as z:
                for i in z.infolist():
                    if i.is_dir(): continue
                    if stat.S_ISLNK(i.external_attr>>16): rec['skipped']+=1; continue
                    with z.open(i) as s: save(i.filename,i.file_size,s)
        else:
            with tarfile.open(p,'r:*') as t:
                for i in t:
                    if not i.isfile(): rec['skipped']+=1; continue
                    with t.extractfile(i) as s: save(i.name,i.size,s)
        rec['status']='OK'
    except Exception as e: rec.update(status='FAILED',error=str(e))
    print('EXTRACT',rec,flush=True); return rec

def convert(root,p,ffmpeg,native=False):
    suffix='_pcm_native.wav' if native else '_12k.wav'
    # Include source extension for collision-free output names across codecs.
    target=p.with_name(p.stem+'_'+p.suffix[1:].lower()+suffix)
    rec=dict(file=str(target.relative_to(root)),derived_from=str(p.relative_to(root)),kind='conversion',source_sha256=sha(p),rate_policy='native' if native else 12000)
    try:
        if not target.exists():
            with tempfile.TemporaryDirectory(prefix='.ats_ffmpeg_',dir=p.parent) as tmp:
                temp=Path(tmp)/target.name
                cmd=[ffmpeg,'-nostdin','-v','error','-xerror','-i',str(p),'-map','0:a:0','-ac','1']
                if not native: cmd+=['-ar','12000']
                cmd+=['-c:a','pcm_s16le','-n',str(temp)]
                subprocess.run(cmd,check=True,timeout=900)
                wav_info(temp)
                with temp.open('rb') as f: atomic_copy(f,target,expected=temp.stat().st_size)
            rec['status']='converted'
        else: rec['status']='existing'
        rec.update(inspect(target))
        if rec['channels']!=1 or rec['bits']!=16 or (not native and rec['rate']!=12000): raise ValueError('Unexpected output WAV format')
    except Exception as e: rec.update(status='FAILED',error=str(e))
    print(rec['status'],rec['file'],rec.get('error',''),flush=True); return rec

def main():
    p=argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--dest',type=Path,default=Path('tests/fixtures/radio'))
    p.add_argument('--mode',action='append',type=str.upper,help='Repeat: SSTV, CW, WEFAX, PSK31, PSK125 etc.')
    p.add_argument('--local-only',action='store_true',help='No network; extract and convert files already present')
    p.add_argument('--no-extract',action='store_true')
    p.add_argument('--no-convert',action='store_true')
    p.add_argument('--native-rate',action='store_true',help='Keep native sample rate instead of 12 kHz in derived WAV')
    p.add_argument('--normalize-wav',action='store_true',help='Also create 12 kHz derivatives of existing mono/stereo audio WAV; skips known PSK63 contest archive (may be IQ)')
    p.add_argument('--convert-mp3',action='store_true',help='Compatibility option; conversion is already default')
    p.add_argument('--cw-per-speed',type=int,default=1,choices=range(1,4))
    p.add_argument('--skip-iss',action='store_true',help='Skip the 168 MB ISS archive download')
    p.add_argument('--list',action='store_true')
    a=p.parse_args(); root=a.dest.resolve()
    known={'FT8','FT4','FT2','FT_MIXED','WSPR','CW','RTTY','RTTY_DWD','NAVTEX','PSK31','PSK63','PSK125','DTMF','SSTV','WEFAX'}
    if a.mode and set(a.mode)-known: p.error('Unknown mode: '+', '.join(sorted(set(a.mode)-known)))
    def selected(relative):
        return not a.mode or relative.split('/')[0].upper() in a.mode
    if a.list:
        for entry in SOURCES:
            if selected(entry[0]): print(*entry,sep=' | ')
        print('Dynamic sources: ARRL CW 5/7.5/10/15/20/25/30/35/40 WPM; SSTV lossless test cards; Internet Archive WEFAX')
        return 0
    ffmpeg=shutil.which('ffmpeg') if not a.no_convert else None
    if not a.no_convert and not ffmpeg: p.error('FFmpeg not found on PATH. Install it or use --no-convert.')
    root.mkdir(parents=True,exist_ok=True); records=[]
    def error(name,e):
        print('FAILED',name,e,flush=True); records.append(dict(source=name,status='FAILED',error=str(e)))
    if not a.local_only:
        for entry in SOURCES:
            if selected(entry[0]) and not (a.skip_iss and entry[0].startswith('SSTV/ISS/')): records.append(fetch(root,entry))
        if selected('SSTV/'):
            for mode,slug in SSTV_PAGES.items():
                try:
                    for entry in discover_sstv(mode,slug): records.append(fetch(root,entry))
                except Exception as e: error('SSTV test card '+mode,e)
        if selected('CW/'):
            for wpm in (5,7.5,10,15,20,25,30,35,40):
                try:
                    done=0
                    for pair in discover_cw(wpm,a.cw_per_speed):
                        result=[fetch(root,e) for e in pair]; records.extend(result)
                        if all(r['status']!='FAILED' for r in result): done+=1
                        if done>=a.cw_per_speed: break
                    if done<a.cw_per_speed: error(f'CW {wpm} WPM coverage',f'{done} complete pairs')
                except Exception as e: error(f'CW {wpm} WPM',e)
        if selected('WEFAX/'):
            try: records.append(fetch(root,discover_ia()))
            except Exception as e: error('Internet Archive WEFAXFile1',e)
    def local_files():
        return [f for f in root.rglob('*') if f.is_file() and not f.is_symlink() and root in f.resolve().parents and not any(part.startswith('.ats_') for part in f.relative_to(root).parts) and selected(f.relative_to(root).as_posix())]
    if not a.no_extract:
        for f in local_files():
            if archive_file(f): records.append(extract(root,f))
    if ffmpeg:
        for f in local_files():
            ext=f.suffix.lower()
            if ext not in AUDIO or f.name.endswith(('_12k.wav','_pcm_native.wav')): continue
            if 'eapsk63-2017-40m-imd' in f.as_posix().lower(): continue # possible complex IQ, not ordinary mono audio
            if ext=='.wav':
                if not a.normalize_wav: continue
                try:
                    inf=wav_info(f)
                    if inf['channels']==1 and inf['bits']==16 and (a.native_rate or inf['rate']==12000): continue
                except Exception: pass
            try: records.append(convert(root,f,ffmpeg,a.native_rate))
            except Exception as e: error(str(f),e)
    inventory={}
    for f in local_files():
        if f.suffix.lower() not in AUDIO: continue
        mode=f.relative_to(root).parts[0] if f.parent!=root else 'ROOT_LOCAL'
        inventory.setdefault(mode,dict(audio_files=0,wav_files=0,derived_wav=0))
        inventory[mode]['audio_files']+=1
        inventory[mode]['wav_files']+=int(f.suffix.lower()=='.wav')
        inventory[mode]['derived_wav']+=int(f.name.endswith(('_12k.wav','_pcm_native.wav')))
    manifest={'version':3,'note':'Counts are files, not verified protocol coverage. Provenance is source-reported. Preserve originals; check licenses before redistribution. IQ data not automatically converted. MP3 decoding does not restore lost information.','records':records,'inventory':inventory,'manual_or_missing_sources':MANUAL}
    name='manifest_v3_'+dt.datetime.now(dt.timezone.utc).strftime('%Y%m%dT%H%M%S_%fZ')+'.json'
    (root/name).write_text(json.dumps(manifest,indent=2,ensure_ascii=False),encoding='utf-8')
    print('\nInventory (file counts, not decode verification):')
    for k,v in sorted(inventory.items()): print(k,v)
    fails=sum(r.get('status')=='FAILED' for r in records)
    print(f'\nManifest: {root/name}\nFailed operations: {fails}. Review manifest and manual sources.')
    return 1 if fails else 0

if __name__=='__main__': raise SystemExit(main())
