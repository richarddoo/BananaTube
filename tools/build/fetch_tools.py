import urllib.request, os, sys, zipfile, hashlib, time
base = os.environ['BT_BUILD_DIR']
def dl(url, fn, expect=None):
    if os.path.exists(fn) and (not expect or hashlib.sha256(open(fn,'rb').read()).hexdigest()==expect):
        print('cached', os.path.basename(fn)); return
    print('downloading', url)
    t=time.time()
    req = urllib.request.Request(url, headers={'User-Agent':'bananatube-build'})
    with urllib.request.urlopen(req, timeout=60) as r, open(fn+'.part','wb') as f:
        while True:
            b = r.read(1<<20)
            if not b: break
            f.write(b)
    os.replace(fn+'.part', fn)
    h = hashlib.sha256(open(fn,'rb').read()).hexdigest()
    print('  %.1f MB in %.1fs sha256=%s' % (os.path.getsize(fn)/1048576, time.time()-t, h))
    if expect and h != expect: raise SystemExit('SHA256 MISMATCH '+fn)
    return h
# Zig 0.17.1
zig_zip = os.path.join(base, 'zig.zip')
dl('https://ziglang.org/download/0.17.1/zig-x86_64-windows-0.17.1.zip', zig_zip, 'b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e')
zig_dir = os.path.join(base, 'zig')
if not os.path.exists(zig_dir):
    print('extracting zig...')
    with zipfile.ZipFile(zig_zip) as z:
        top = z.namelist()[0].split('/')[0]
        z.extractall(base)
        os.replace(os.path.join(base, top), zig_dir)
print('zig exe:', os.path.exists(os.path.join(zig_dir,'zig.exe')))
# QuickJS-ng
qjs = os.path.join(base, 'qjs-linux-aarch64')
dl('https://github.com/quickjs-ng/quickjs/releases/download/v0.18.0/qjs-linux-aarch64', qjs, '2c005c7171424a598d31c53c8dc4a0ae2e4958eb6fbb37908c885a307c78187c')
# yt-dlp zipimport binary 2026.12.12
ytdlp = os.path.join(base, 'yt-dlp')
dl('https://github.com/yt-dlp/yt-dlp/releases/download/2026.12.12/yt-dlp', ytdlp, '64dc23fcd1838b1c085d20b4e60c63add7d8847f93348f58f28dc91ddf9a07cf')
print('done')
