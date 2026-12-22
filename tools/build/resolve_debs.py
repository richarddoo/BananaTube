import os, lzma, re, urllib.request, hashlib, subprocess, time, sys

base = os.environ['BT_BUILD_DIR']
idx = os.path.join(base, 'Packages.xz')
if not os.path.exists(idx):
    urllib.request.urlretrieve('https://deb.debian.org/debian/dists/trixie/main/binary-arm64/Packages.xz', idx)
raw = lzma.open(idx, 'rt', encoding='utf-8', errors='replace').read()
pkgs = {}; prov = {}
for para in raw.split('\n\n'):
    if not para.strip(): continue
    d = {}; key = None
    for line in para.split('\n'):
        if line.startswith(' ') and key: d[key] += '\n' + line
        elif ': ' in line:
            k,v = line.split(': ',1); d[k]=v; key=k
    name = d.get('Package')
    if not name: continue
    pkgs[name] = d
    for p in (d.get('Provides') or '').split(','):
        p = p.strip().split(' ')[0].split(':')[0]
        if p: prov.setdefault(p, name)

# System-provided libs (BananaOS 0.8.1) that we do NOT bundle:
SKIP = {
 'libc6','libc-bin','libgcc-s1','libstdc++6','zlib1g','libasound2t64','libfreetype6','libpng16-16t64',
 'libdrm2','libegl1','libgles2','libgbm1','libsdl2-2.0-0','libsdl2-ttf-2.0-0',
 'libssl3t64','libcurl4t64','libudev1','libexpat1','libbz2-1.0','liblzma5',
}
# resolve deps
def parse_deps(s):
    out=[]
    for part in (s or '').split(','):
        part=part.strip()
        if not part: continue
        alts=[a.strip() for a in part.split('|')]
        out.append(alts)
    return out
def pick(alt):
    for a in alt:
        n = a.split(' ')[0].split(':')[0]
        if n in pkgs: return n
        if n in prov: return prov[n]
    return None
roots = ['libmpv2','libsdl2-2.0-0','libsdl2-ttf-2.0-0']
want=set(); missing=set()
stack=list(roots)
while stack:
    n=stack.pop()
    if n in want or n in SKIP: continue
    if n not in pkgs:
        # try provides
        if n in prov: n=prov[n]
        else: missing.add(n); continue
    want.add(n)
    for alts in parse_deps(pkgs[n].get('Depends')):
        c=pick(alts)
        if c and c not in want and c not in SKIP: stack.append(c)
print('runtime packages (%d):' % len(want))
for n in sorted(want): print(' ', n, pkgs[n]['Version'], pkgs[n].get('Size'))
print('total download size MB:', round(sum(int(pkgs[n].get('Size','0')) for n in want)/1048576,1))
if missing: print('MISSING:', sorted(missing))
# dev/header-only packages
hdr = ['libmpv-dev','libsdl2-dev','libsdl2-ttf-dev']
allpk = sorted(want | set(hdr))
os.makedirs(os.path.join(base,'debs'), exist_ok=True)
sysroot = os.path.join(base,'sysroot')
os.makedirs(sysroot, exist_ok=True)
def fetch(pkg):
    d=pkgs[pkg]; fn=os.path.join(base,'debs', os.path.basename(d['Filename']))
    if not os.path.exists(fn):
        url='https://deb.debian.org/debian/'+d['Filename']
        req=urllib.request.Request(url, headers={'User-Agent':'bananatube-build'})
        with urllib.request.urlopen(req, timeout=60) as r, open(fn+'.part','wb') as f:
            while True:
                b=r.read(1<<20)
                if not b: break
                f.write(b)
        os.replace(fn+'.part', fn)
    return fn
def ar_extract(fn, outdir):
    data=open(fn,'rb').read()
    if not data.startswith(b'!<arch>\n'): raise RuntimeError('not ar '+fn)
    pos=8; members={}
    while pos+60 <= len(data):
        hdr=data[pos:pos+60]; name=hdr[:16].decode('latin1').strip().rstrip('/')
        size=int(hdr[48:58].decode().strip()); pos+=60
        content=data[pos:pos+size]; pos+=size+(size&1)
        members[name]=content
    dname=[k for k in members if k.startswith('data.tar')][0]
    os.makedirs(outdir, exist_ok=True)
    tf=os.path.join(outdir,'.data.tar')
    open(tf,'wb').write(members[dname])
    try:
        if dname.endswith('.zst'):
            import zstandard
            with open(tf,'rb') as f, zstandard.ZstdDecompressor().stream_reader(f) as r:
                open(tf+'.raw','wb').write(r.read()); os.replace(tf+'.raw',tf); dname=dname[:-4]
        import tarfile
        with tarfile.open(tf,'r:*') as t:
            t.extractall(outdir, filter='data')
    finally:
        if os.path.exists(tf): os.remove(tf)
t0=time.time()
for pkg in allpk:
    fn=fetch(pkg)
    ar_extract(fn, os.path.join(sysroot, pkg.replace(':','_')))
    print('extracted', pkg, os.path.getsize(fn))
print('all extracted in %.1fs' % (time.time()-t0))
