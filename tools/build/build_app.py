import os, subprocess, sys
base = os.environ['BT_BUILD_DIR']
proj = os.environ.get('BT_PROJECT_DIR') or os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
zig = os.path.join(base, 'zig', 'zig.exe')
sysroot = os.path.join(base, 'sysroot')
bp = os.path.join(base, 'bp-release', 'BananaPlayer')
outdir = os.path.join(base, 'out'); os.makedirs(outdir, exist_ok=True)
srcs = [os.path.join(proj,'src',f) for f in ('main.cpp','player.cpp','extractor.cpp','fast_resolver.cpp','http_stream.cpp','touch.cpp','sponsorblock.cpp','extras.cpp','auth.cpp','watchtrack.cpp','youtube.cpp','thumbs.cpp','topgl.cpp','icons.cpp','updater.cpp','shorts.cpp','downloads.cpp','lidsleep.cpp','localprofile.cpp','kidsfeed.cpp')]
out = os.path.join(outdir, 'bananatube')
cmd = [zig, 'c++', '-target', 'aarch64-linux-gnu.2.38', '-O2', '-s', '-std=c++17', '-Wall', '-Wextra', '-Wno-unused-parameter',
       '-I'+os.path.join(sysroot,'usr','include'),
       '-I'+os.path.join(sysroot,'usr','include','SDL2'),
       '-I'+os.path.join(sysroot,'usr','include','aarch64-linux-gnu'),
       '-I'+os.path.join(proj,'src'),'-I'+os.path.join(proj,'third_party')] + srcs + [
       '-o', out,
       '-L'+os.path.join(base,'sysroot_device'),
       '-L'+os.path.join(sysroot,'usr','lib','aarch64-linux-gnu'),
       '-L'+os.path.join(bp,'lib'),
       '-Wl,-rpath,$ORIGIN/../lib',
       '-l:libmpv.so.2', '-l:libSDL2-2.0.so.0', '-l:libSDL2_ttf-2.0.so.0', '-l:libSDL2_image-2.0.so.0', '-l:libcurl.so.4',
       '-lpthread', '-ldl', '-lm']
print('running zig c++...')
r = subprocess.run(cmd)
print('exit', r.returncode)
if r.returncode == 0:
    print('built', out, os.path.getsize(out))
