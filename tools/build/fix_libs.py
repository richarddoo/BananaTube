import os, io, tarfile
base=os.environ['BT_BUILD_DIR']
sysroot=os.path.join(base,'sysroot')
def ar_members(data):
    pos=8; out={}
    while pos+60<=len(data):
        hdr=data[pos:pos+60]; name=hdr[:16].decode('latin1').strip().rstrip('/')
        size=int(hdr[48:58].decode().strip()); pos+=60
        out[name]=data[pos:pos+size]; pos+=size+(size&1)
    return out
for deb in ('libsdl2-2.0-0_2.32.4+dfsg-1_arm64.deb','libsdl2-ttf-2.0-0_2.24.0+dfsg-2_arm64.deb','libcurl4t64_8.14.1-2+deb13u7_arm64.deb'):
    fn=os.path.join(base,'debs',deb)
    mem=ar_members(open(fn,'rb').read())
    dn=[k for k in mem if k.startswith('data.tar')][0]
    tf=tarfile.open(fileobj=io.BytesIO(mem[dn]), mode='r:*')
    for m in tf.getmembers():
        if '/lib/aarch64-linux-gnu/' in m.name and 'libSDL2' in m.name or '/lib/aarch64-linux-gnu/libcurl' in m.name or 'libSDL2' in m.name:
            if not m.isfile(): continue
            rel=m.name
            while rel.startswith('./'): rel=rel[2:]
            if not rel.startswith('usr/lib/aarch64-linux-gnu/'): continue
            dest=os.path.join(sysroot, rel.replace('/','\\'))
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with open(dest,'wb') as f: f.write(tf.extractfile(m).read())
            print('wrote', rel, m.size)
print('sysroot libs:', [(f, os.path.getsize(os.path.join(sysroot,'usr/lib/aarch64-linux-gnu',f))) for f in os.listdir(os.path.join(sysroot,'usr/lib/aarch64-linux-gnu'))])
