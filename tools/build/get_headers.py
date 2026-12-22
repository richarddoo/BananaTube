import os, lzma, urllib.request, tarfile, io
base=os.environ['BT_BUILD_DIR']
raw=lzma.open(os.path.join(base,'Packages.xz'),'rt',encoding='utf-8',errors='replace').read()
pkgs={}
for para in raw.split('\n\n'):
    if not para.strip(): continue
    d={}; key=None
    for line in para.split('\n'):
        if line.startswith(' ') and key: d[key]+='\n'+line
        elif ': ' in line:
            k,v=line.split(': ',1); d[k]=v; key=k
    if 'Package' in d: pkgs[d['Package']]=d
def ar_members(data):
    pos=8; out={}
    while pos+60<=len(data):
        hdr=data[pos:pos+60]; name=hdr[:16].decode('latin1').strip().rstrip('/')
        size=int(hdr[48:58].decode().strip()); pos+=60
        out[name]=data[pos:pos+size]; pos+=size+(size&1)
    return out
want = {
 'libmpv-dev': ['usr/include/mpv'],
 'libsdl2-dev': ['usr/include/SDL2'],
 'libsdl2-ttf-dev': ['usr/include/SDL2'],
 'libcurl4-openssl-dev': ['usr/include/curl','usr/include/aarch64-linux-gnu/curl','usr/include/x86_64-linux-gnu/curl'],
 'libcurl4t64': ['usr/lib/aarch64-linux-gnu/libcurl.so.4'],
 'libsdl2-2.0-0': ['usr/lib/aarch64-linux-gnu/libSDL2-2.0.so.0'],
 'libsdl2-ttf-2.0-0': ['usr/lib/aarch64-linux-gnu/libSDL2_ttf-2.0.so.0'],
}
for name, prefixes in want.items():
    if name not in pkgs:
        # try t64 names / variants
        cand=[k for k in pkgs if k.startswith(name)]
        print('MISSING', name, 'candidates', cand[:5]); continue
    d=pkgs[name]; fn=os.path.join(base,'debs',os.path.basename(d['Filename']))
    if not os.path.exists(fn):
        url='https://deb.debian.org/debian/'+d['Filename']
        print('fetch', name, url)
        req=urllib.request.Request(url, headers={'User-Agent':'bananatube-build'})
        os.makedirs(os.path.dirname(fn),exist_ok=True)
        with urllib.request.urlopen(req,timeout=60) as r, open(fn+'.part','wb') as f:
            while True:
                b=r.read(1<<20)
                if not b: break
                f.write(b)
        os.replace(fn+'.part',fn)
    mem=ar_members(open(fn,'rb').read())
    dn=[k for k in mem if k.startswith('data.tar')][0]
    tf=tarfile.open(fileobj=io.BytesIO(mem[dn]), mode='r:*')
    count=0
    for m in tf.getmembers():
        path=m.name.lstrip('./')
        if not any(path==p or path.startswith(p+'/') for p in prefixes): continue
        if not (m.isfile() or m.issym()): continue
        dest=os.path.join(base,'sysroot',path.replace('/','\\'))
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        if m.issym():
            if os.path.lexists(dest): os.remove(dest)
            os.symlink(m.linkname, dest); count+=1
        else:
            with open(dest,'wb') as f: f.write(tf.extractfile(m).read())
            count+=1
    print('extracted', name, count, 'entries')
print('headers mpv:', os.listdir(os.path.join(base,'sysroot','usr','include','mpv')))
print('curl dirs:', os.listdir(os.path.join(base,'sysroot','usr','include'))[:20])
print('lib dir:', os.listdir(os.path.join(base,'sysroot','usr','lib','aarch64-linux-gnu')))
