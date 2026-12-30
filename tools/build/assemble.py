import os, shutil, urllib.request, zipfile, struct, zlib, time
base=os.environ['BT_BUILD_DIR']; proj=os.environ.get('BT_PROJECT_DIR') or os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
out=os.path.join(base,'out'); ports=os.path.join(out,'ports'); app=os.path.join(ports,'BananaTube')
if os.path.exists(ports): shutil.rmtree(ports)
for d in ('bin','lib','tools','share/bananatube/fonts','share/bananatube/licenses'): os.makedirs(os.path.join(app,d.replace('/','\\')), exist_ok=True)
os.makedirs(os.path.join(ports,'media','box'), exist_ok=True)
def cp(src,dst,mode=None):
    shutil.copyfile(src,dst)
    if mode is not None: os.chmod(dst, mode)
# binary
cp(os.path.join(out,'bananatube'), os.path.join(app,'bin','bananatube'), 0o755)
# runtime closure libs from Banana Player release bundle
bp=os.path.join(base,'bp-release','BananaPlayer')
libs=['libass.so.9','libavcodec.so.61','libavdevice.so.61','libavfilter.so.10','libavformat.so.61','libavutil.so.59','libdav1d.so.6','libexpat.so.1','libfontconfig.so.1','libfribidi.so.0','libglib-2.0.so.0','libgraphite2.so.3','libharfbuzz.so.0','libmpv.so.2','libpcre2-8.so.0','libplacebo.so.349','libswresample.so.5','libswscale.so.8','libuchardet.so.0']
for l in libs: cp(os.path.join(bp,'lib',l), os.path.join(app,'lib',l), 0o755)
# fonts
share=os.path.join(bp,'share','banana-player')
for f in ('Inter-Regular.ttf','Inter-Bold.ttf'): cp(os.path.join(share,'fonts',f), os.path.join(app,'share','bananatube','fonts',f))
for f in ('Inter-LICENSE.txt','uchardet-COPYING.txt'): cp(os.path.join(share,'licenses',f), os.path.join(app,'share','bananatube','licenses',f))
cp(os.path.join(bp,'LICENSE'), os.path.join(app,'share','bananatube','licenses','BananaPlayer-MIT.txt'))
cp(os.path.join(proj,'packaging','launch.sh'), os.path.join(app,'launch.sh'), 0o755)
# tools
cp(os.path.join(base,'yt-dlp'), os.path.join(app,'tools','yt-dlp'), 0o755)
cp(os.path.join(base,'qjs-linux-aarch64'), os.path.join(app,'tools','qjs'), 0o755)
cp(os.path.join(proj,'packaging','apply-update.py'), os.path.join(app,'tools','apply-update.py'), 0o755)
cp(os.path.join(proj,'packaging','extract_fast.py'), os.path.join(app,'tools','extract_fast.py'), 0o755)
cp(os.path.join(proj,'packaging','import_tool.py'), os.path.join(app,'tools','import_tool.py'), 0o755)
cp(os.path.join(proj,'packaging','kids_feed.py'), os.path.join(app,'tools','kids_feed.py'), 0o755)
# licences download
lics={
 'yt-dlp-LICENSE.txt':'https://raw.githubusercontent.com/yt-dlp/yt-dlp/2026.12.12/LICENSE',
 'yt-dlp-THIRD_PARTY_LICENSES.txt':'https://raw.githubusercontent.com/yt-dlp/yt-dlp/2026.12.12/THIRD_PARTY_LICENSES.txt',
 'quickjs-ng-LICENSE.txt':'https://raw.githubusercontent.com/quickjs-ng/quickjs/v0.18.0/LICENSE',
 'mpv-LICENSE.txt':'https://raw.githubusercontent.com/mpv-player/mpv/v0.40.0/Copyright',
 'ffmpeg-COPYING.LGPLv2.1':'https://raw.githubusercontent.com/FFmpeg/FFmpeg/n7.1.1/COPYING.LGPLv2.1',
 'libplacebo-COPYING':'https://raw.githubusercontent.com/haasn/libplacebo/v7.349.0/LICENSE',
 'libass-COPYING':'https://raw.githubusercontent.com/libass/libass/0.17.3/COPYING',
 'dav1d-LICENSE':'https://raw.githubusercontent.com/videolan/dav1d/1.5.1/COPYING',
 'harfbuzz-COPYING':'https://raw.githubusercontent.com/harfbuzz/harfbuzz/10.2.0/COPYING',
 'fontconfig-COPYING':'https://raw.githubusercontent.com/fontconfig/fontconfig/2.15.0/COPYING',
 'glib-LGPL-2.1.txt':'https://raw.githubusercontent.com/GNOME/glib/2.84.4/LICENSES/LGPL-2.1-or-later.txt',
 'fribidi-COPYING':'https://raw.githubusercontent.com/fribidi/fribidi/v1.0.16/COPYING',
 'libexpat-COPYING':'https://raw.githubusercontent.com/libexpat/libexpat/R_2_6_4/expat/COPYING',
 'pcre2-LICENCE':'https://raw.githubusercontent.com/PCRE2Project/pcre2/pcre2-10.46/LICENCE.md',
 'graphite2-COPYING':'https://raw.githubusercontent.com/silnrsi/graphite/master/COPYING',
}
ld=os.path.join(app,'share','bananatube','licenses')
for name,url in lics.items():
    dst=os.path.join(ld,name)
    if not os.path.exists(dst):
        try:
            req=urllib.request.Request(url, headers={'User-Agent':'bananatube-build'})
            data=urllib.request.urlopen(req, timeout=20).read()
            open(dst,'wb').write(data); print('licence', name, len(data))
        except Exception as e:
            print('licence fetch failed', name, e)
# notice
open(os.path.join(ld,'NOTICE.md'),'w',encoding='utf-8',newline='\n').write('''# BananaTube third-party notices

BananaTube PoC source: MIT License (BananaTube contributors). Portions adapted from Banana Player
(https://github.com/tonywei92/banana-player), Copyright (c) 2026 tonywei92, MIT License.

Bundled runtime libraries (aarch64) in ../lib are the minimal closure used by libmpv:
- mpv / libmpv 0.40.0 (GPL-2.0-or-later; see mpv-LICENSE.txt)
- FFmpeg 7.1.1 libavcodec/libavformat/libavutil/libavfilter/libavdevice/libswscale/libswresample (LGPL-2.1-or-later build; see ffmpeg-COPYING.LGPLv2.1)
- libplacebo 7.349.0 (LGPL-2.1-or-later), libass 0.17.3 (ISC), libdav1d 1.5.1 (BSD-2-Clause),
  libuchardet 0.0.8 (MPL-1.1/LGPL-2.1+/GPL-2.0+), libfontconfig 2.15.0 (MIT-style), libexpat 2.6.4 (MIT),
  libfribidi 1.0.16 (LGPL-2.1+), libglib-2.0 2.84.4 (LGPL-2.1+), libharfbuzz 10.2.0 (MIT),
  libgraphite2 (LGPL-2.1+/MPL-2.0), libpcre2-8 10.46 (BSD-3-Clause).
- System-provided on BananaOS (not bundled): SDL2, SDL2_ttf, SDL2_image, ALSA, FreeType, zlib, OpenSSL, libcurl, libdrm, Mesa/EGL/GLES.

Bundled tools:
- extract_fast.py (BananaTube fast InnerTube resolver; MIT License, same as BananaTube)
- kids_feed.py (BananaTube anonymous Kids Home feed builder; MIT License, same as BananaTube)
- yt-dlp 2026.12.12 (Unlicense; zipimport executable also includes ISC meriyah and MIT astring code; see yt-dlp-LICENSE.txt and yt-dlp-THIRD_PARTY_LICENSES.txt)
- QuickJS-ng 0.18.0 qjs (MIT; see quickjs-ng-LICENSE.txt)

Fonts (SIL Open Font License 1.1):
- Inter, Regular and Bold weights (see Inter-LICENSE.txt)

SponsorBlock (Phase 4): segment data from the public SponsorBlock API (https://sponsor.ajay.app), Copyright (c) SponsorBlock contributors, licensed under CC BY-NC-SA 4.0 (https://creativecommons.org/licenses/by-nc-sa/4.0/). BananaTube performs read-only per-video lookups, caches segments locally, and is not affiliated with or endorsed by SponsorBlock. SponsorBlock extension code (GPL-3.0-or-later) is not used.

Return YouTube Dislike (Phase 6): community like/dislike/rating estimates fetched read-only from the public Return YouTube Dislike API (https://returnyoutubedislike.com / returnyoutubedislikeapi.com), no voting or account data; BananaTube is not affiliated with or endorsed by Return YouTube Dislike. No Return YouTube Dislike code is reused.

DeArrow (Phase 6): community title branding fetched read-only from https://sponsor.ajay.app/api/branding/<hash prefix>, data Copyright (c) DeArrow/SponsorBlock contributors, licensed CC BY-NC-SA 4.0 (https://creativecommons.org/licenses/by-nc-sa/4.0/). Only titles are replaced; DeArrow extension code (GPL-3.0-or-later) is not used. BananaTube is not affiliated with or endorsed by DeArrow.

Account note: BananaTube does not require a Google account. Optional sign-in uses YouTube's TV (TVHTML5) OAuth device-code flow, with public TV client identifiers as used by open-source TV clients (e.g. SmartTube/ReVanced); BananaTube is not affiliated with or endorsed by Google/YouTube. No Google password is handled by BananaTube; the refresh token is stored locally in account.conf under /data/home/.config/bananatube/ and can be revoked at myaccount.google.com/security. While signed in, the Home algorithm profile (your account's subscribed channels and recent watch history synced locally for For You and personal topic tabs, with the TV shelves temporarily shown as fallback while the first build runs), Subscriptions, You > History/Library, and watch-history reporting (disable under Settings > Features > Save watch history) use the account; the local Liked/Saved library stays on this device and is shown in You > Library when signed out.
''')
open(os.path.join(app,'VERSION'),'w',encoding='utf-8',newline='\n').write('0.9.13\n')
# PNG icon 256x256: the yellow banana play-badge logo (shown by BananaOS on the Ports shelf)
cp(os.path.join(proj,'packaging','BananaTube-icon.png'), os.path.join(ports,'media','box','BananaTube.png'), 0o644)
cp(os.path.join(proj,'packaging','BananaTube.sh'), os.path.join(ports,'BananaTube.sh'), 0o755)
# zip with exec permissions
zipfn=os.path.join(out,'BananaTube-0.9.13-aarch64.zip')
if os.path.exists(zipfn): os.remove(zipfn)
with zipfile.ZipFile(zipfn,'w',zipfile.ZIP_DEFLATED,compresslevel=9) as z:
    for root,dirs,files in os.walk(ports):
        for f in files:
            full=os.path.join(root,f); rel=os.path.relpath(full,ports).replace('\\','/')
            zi=zipfile.ZipInfo.from_file(full, rel)
            zi.compress_type=zipfile.ZIP_DEFLATED
            # preserve modes
            mode=0o755 if (rel.endswith('.sh') or rel.endswith('.py') or rel in ('BananaTube/bin/bananatube','BananaTube/tools/qjs','BananaTube/tools/yt-dlp')) else 0o644
            zi.external_attr=(0o100000|mode)<<16
            with open(full,'rb') as src: z.writestr(zi, src.read())
print('ports dir bytes', sum(os.path.getsize(os.path.join(r,f)) for r,_,fs in os.walk(ports) for f in fs))
print('zip', zipfn, os.path.getsize(zipfn))
