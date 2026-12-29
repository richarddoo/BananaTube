#!/usr/bin/env python3
# BananaTube fast anonymous YouTube stream resolver.
# Uses YouTube's visionOS InnerTube player endpoint (no account, cookies, or JS runtime).
# On any unexpected response it exits with code 3 so Extractor can fall back to yt-dlp.
#
# Usage: extract_fast.py <videoId> <quality> [stateDir]
# Output: the same 9 JSON/NA lines as Extractor's yt-dlp invocation.
import sys, os, re, json, gzip, io, time, threading, urllib.request, urllib.error, http.cookiejar

UA_WEB = 'Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36'
UA_VISIONOS = 'Mozilla/5.0 (Macintosh; Intel Mac OS X 15_7_3) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/26.0 Safari/605.1.15'
UA_IOS_PRODUCER = 'com.google.ios.youtubeproducer/0.147.945 (iPhone16,2; U; CPU iOS 18_3_2 like Mac OS X;)'
MAX_HTML = 6 * 1024 * 1024
MAX_JSON = 4 * 1024 * 1024
VISITOR_TTL = 12 * 3600
MAX_ATTEMPTS = 5
FALLBACK_EXIT = 3

class Fallback(Exception):
    pass

class HttpsOnlyRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not isinstance(newurl, str) or not newurl.startswith('https://'):
            raise urllib.error.HTTPError(req.full_url, code, 'non-https redirect', headers, fp)
        return super().redirect_request(req, fp, code, msg, headers, newurl)

def https_url_ok(url):
    if not isinstance(url, str) or len(url) > 16384 or not url.startswith('https://'):
        return False
    return all(33 <= ord(ch) < 127 and ch != '\\' for ch in url)

def make_opener():
    return urllib.request.build_opener(urllib.request.HTTPCookieProcessor(http.cookiejar.CookieJar()),
                                       HttpsOnlyRedirectHandler())

def fetch(opener, url, body=None, headers=None, limit=MAX_JSON):
    if not https_url_ok(url):
        raise Fallback('non-https url')
    req = urllib.request.Request(url, data=body, headers=headers or {}, method='POST' if body is not None else 'GET')
    try:
        with opener.open(req, timeout=15) as r:
            raw = r.read(limit + 1)
            enc = r.headers.get('Content-Encoding', '')
            status = r.status
            final_url = r.geturl()
    except urllib.error.HTTPError as e:
        raise Fallback('http %d' % e.code)
    except Exception as e:
        raise Fallback('network %s' % type(e).__name__)
    if status != 200 or not https_url_ok(final_url):
        raise Fallback('bad response')
    if len(raw) > limit:
        raise Fallback('response too large')
    if enc == 'gzip' or raw[:2] == b'\x1f\x8b':
        try:
            with gzip.GzipFile(fileobj=io.BytesIO(raw)) as gz:
                raw = gz.read(limit + 1)
        except Exception:
            raise Fallback('bad gzip')
        if len(raw) > limit:
            raise Fallback('response too large')
    return raw

def visitor_path(state_dir):
    return os.path.join(state_dir, 'cache', 'yt_visitor.json') if state_dir else None

def load_visitor(video_id, state_dir, opener, force=False):
    path = visitor_path(state_dir)
    if path and not force:
        try:
            with open(path, 'r', encoding='utf-8') as f:
                d = json.load(f)
            if isinstance(d, dict) and time.time() - float(d.get('ts', 0)) < VISITOR_TTL:
                v = d.get('visitor')
                if isinstance(v, str) and 20 <= len(v) <= 2000:
                    return v
        except Exception:
            pass
    headers = {
        'User-Agent': UA_WEB,
        'Accept-Language': 'en-US,en;q=0.9',
        'Accept-Encoding': 'gzip',
    }
    html = fetch(opener, 'https://www.youtube.com/watch?v=' + video_id, headers=headers, limit=MAX_HTML).decode('utf-8', 'replace')
    m = re.search(r'"visitorData"\s*:\s*"([^"]+)"', html)
    if not m:
        raise Fallback('no visitorData')
    visitor = m.group(1)
    if len(visitor) > 2000 or '\\' in visitor or any(ord(c) < 33 or ord(c) >= 127 for c in visitor):
        raise Fallback('bad visitorData')
    if path:
        try:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            tmp = path + '.tmp'
            with open(tmp, 'w', encoding='utf-8') as f:
                json.dump({'ts': time.time(), 'visitor': visitor}, f)
            os.replace(tmp, path)
        except Exception:
            pass
    return visitor

def player_response(video_id, visitor, opener, client_kind='visionos'):
    if client_kind == 'ios_producer':
        # Only H.264 + mp4a formats, no JS player/PO token, and unlike visionOS it can play
        # "made for kids" videos. Same anonymous InnerTube player endpoint and response caps.
        client = {
            'clientName': 'IOS_PRODUCER',
            'clientVersion': '0.147.945',
            'deviceMake': 'Apple',
            'deviceModel': 'iPhone16,2',
            'osName': 'iPhone',
            'osVersion': '18.3.2.22D82',
            'hl': 'en',
            'gl': 'US',
            'timeZone': 'UTC',
            'utcOffsetMinutes': 0,
        }
        ua, client_num, client_ver = UA_IOS_PRODUCER, '92', '0.147.945'
    else:
        client = {
            'clientName': 'VISIONOS',
            'clientVersion': '1.02',
            'deviceMake': 'Apple',
            'deviceModel': 'RealityDevice17,1',
            'userAgent': UA_VISIONOS,
            'osName': 'visionOS',
            'osVersion': '26.5.23O471',
            'hl': 'en',
            'timeZone': 'UTC',
            'utcOffsetMinutes': 0,
        }
        ua, client_num, client_ver = UA_VISIONOS, '101', '1.02'
    body = {
        'context': {'client': client},
        'videoId': video_id,
        'contentCheckOk': True,
        'racyCheckOk': True,
        'playbackContext': {'contentPlaybackContext': {'html5Preference': 'HTML5_PREF_WANTS'}},
    }
    headers = {
        'Content-Type': 'application/json',
        'Accept': 'application/json',
        'X-YouTube-Client-Name': client_num,
        'X-YouTube-Client-Version': client_ver,
        'Origin': 'https://www.youtube.com',
        'Referer': 'https://www.youtube.com/',
        'Accept-Language': 'en-US,en;q=0.9',
        'User-Agent': ua,
        'Accept-Encoding': 'gzip',
        'X-Goog-Visitor-Id': visitor,
    }
    raw = fetch(opener, 'https://www.youtube.com/youtubei/v1/player?prettyPrint=false',
                body=json.dumps(body, separators=(',', ':')).encode('utf-8'),
                headers=headers, limit=MAX_JSON)
    try:
        return json.loads(raw)
    except Exception:
        raise Fallback('bad json')

def parse_int(v):
    try:
        return int(v)
    except Exception:
        try:
            return int(float(v))
        except Exception:
            return None

def https_url(f):
    u = f.get('url')
    if not isinstance(u, str) or len(u) > 4000 or not https_url_ok(u):
        return None
    return u

def probe_url(url, clen):
    # Mirrors HttpStreams::probeUrl: only a real HTTP 401/403/410 denial should block playback;
    # transient network errors/timeouts let mpv try the stream instead of stalling resolution.
    if not https_url_ok(url) or len(url) > 4000:
        return False
    off = 2 * 1024 * 1024
    if clen is not None and clen > 0:
        off = min(off, clen - 65536) if clen > 1200000 else 0
    if off < 0:
        off = 0
    req = urllib.request.Request(url, headers={'User-Agent': UA_WEB, 'Range': 'bytes=%d-%d' % (off, off + 2047)})
    try:
        with make_opener().open(req, timeout=8) as r:
            return r.status in (200, 206, 416)
    except urllib.error.HTTPError as e:
        return e.code not in (401, 403, 410)
    except Exception:
        return True

def probe_url_pair(video_url, video_clen, audio_url, audio_clen, skip=False):
    # Prefetches verify URLs by downloading them with Range requests immediately, so skip the redundant probe.
    if skip:
        return True
    # Probe video and audio concurrently to keep the fast resolver latency low.
    res = [False, False]
    def worker(i, url, clen):
        res[i] = probe_url(url, clen)
    threads = [
        threading.Thread(target=worker, args=(0, video_url, video_clen)),
        threading.Thread(target=worker, args=(1, audio_url, audio_clen)),
    ]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    return res[0] and res[1]

def candidate_urls(data, quality, portrait=False):
    ps = data.get('playabilityStatus') or {}
    if ps.get('status') != 'OK':
        raise Fallback('playability %s' % ps.get('status'))
    sd = data.get('streamingData') or {}
    adaptive = sd.get('adaptiveFormats')
    if not isinstance(adaptive, list) or not adaptive:
        raise Fallback('no adaptive formats')
    quality = int(quality)
    if portrait:
        max_h = 854 if quality >= 480 else 640
        max_area = 450000 if quality >= 480 else 330000
    else:
        max_h = 720 if quality >= 720 else (480 if quality >= 480 else 360)
        max_area = 0
    vcands = []
    pwithin = []
    acands = []
    for f in adaptive:
        if not isinstance(f, dict):
            continue
        mt = f.get('mimeType')
        if not isinstance(mt, str):
            continue
        u = https_url(f)
        if not u or f.get('signatureCipher') or f.get('cipher'):
            continue
        if mt.startswith('video/mp4') and 'avc1' in mt:
            h = parse_int(f.get('height'))
            w = parse_int(f.get('width'))
            if h is None or h <= 0 or w is None or w <= 0:
                continue
            fps = parse_int(f.get('fps')) or 0
            br = parse_int(f.get('bitrate')) or parse_int(f.get('averageBitrate')) or 0
            if portrait:
                # Vertical Shorts: prefer lightweight tiers capped by both height (640/854) and pixel
                # budget (330k/450k); if none qualify, fall back to the smallest vertical rendition.
                area = w * h
                cand = (area, 1 if h >= w else 0, fps, br, u, parse_int(f.get('contentLength')))
                vcands.append(cand)
                if h <= max_h and area <= max_area:
                    pwithin.append(cand)
            elif h <= max_h:
                vcands.append((h, 0, fps, br, u, parse_int(f.get('contentLength'))))
        elif mt.startswith('audio/mp4') and 'mp4a' in mt:
            at = f.get('audioTrack') if isinstance(f.get('audioTrack'), dict) else {}
            default = 1 if at.get('audioIsDefault') is True else 0
            original = 0 if 'acont=dubbed' in u else 1
            acands.append((
                default,
                original,
                parse_int(f.get('bitrate')) or parse_int(f.get('averageBitrate')) or 0,
                parse_int(f.get('sampleRate')) or 0,
                u,
                parse_int(f.get('contentLength')),
            ))
    if not vcands or not acands:
        raise Fallback('no avc1/mp4a format')
    if portrait:
        if pwithin:
            vert = [c for c in pwithin if c[1]]
            pool = vert or pwithin
            pool.sort(key=lambda c: (c[0], c[2], c[3]), reverse=True)
        else:
            vert = [c for c in vcands if c[1]]
            pool = vert or vcands
            pool.sort(key=lambda c: (c[0], c[2], c[3]))
        v = pool[0]
        vcands = [(v[0], v[1], v[2], v[3], v[4], v[5])]
    else:
        vcands.sort(reverse=True)
    acands.sort(reverse=True)
    return vcands[0][4], vcands[0][5], acands[0][4], acands[0][5]

def build_fields(video_id, data, quality, portrait=False, skip_probe=False):
    vd = data.get('videoDetails') or {}
    if not isinstance(vd, dict):
        vd = {}
    if vd.get('videoId') != video_id:
        raise Fallback('video id mismatch')
    micro_live = (((data.get('microformat') or {}).get('playerMicroformatRenderer') or {}).get('liveBroadcastDetails') or {})
    if vd.get('isLive') is True or vd.get('isUpcoming') is True or micro_live.get('isLiveNow') is True:
        raise Fallback('live')
    video_url, video_clen, audio_url, audio_clen = candidate_urls(data, quality, portrait)
    if not probe_url_pair(video_url, video_clen, audio_url, audio_clen, skip_probe):
        raise Fallback('restricted stream URLs')
    title = vd.get('title') if isinstance(vd.get('title'), str) else ''
    uploader = vd.get('author') if isinstance(vd.get('author'), str) else ''
    channel = vd.get('ownerChannelName') if isinstance(vd.get('ownerChannelName'), str) else ''
    duration = parse_int(vd.get('lengthSeconds'))
    return [
        json.dumps(video_id),
        json.dumps(title),
        json.dumps(uploader) if uploader else 'NA',
        json.dumps(channel) if channel else 'NA',
        json.dumps(duration) if duration is not None else 'NA',
        'false',
        json.dumps('not_live'),
        json.dumps([
            {'url': video_url, 'vcodec': 'avc1', 'acodec': 'none'},
            {'url': audio_url, 'vcodec': 'none', 'acodec': 'mp4a'},
        ], separators=(',', ':')),
        'NA',
    ]

def resolve(video_id, quality, state_dir, portrait=False, skip_probe=False):
    last = 'unavailable'
    opener = make_opener()
    visitor = None
    refreshed = False
    for attempt in range(MAX_ATTEMPTS):
        try:
            # Reuse the cached anonymous visitor; refresh it once only if YouTube rejects it/playability.
            if visitor is None:
                visitor = load_visitor(video_id, state_dir, opener, force=False)
            data = player_response(video_id, visitor, opener)
            ps = data.get('playabilityStatus') or {}
            used_alt = False
            # Made-for-kids videos report UNPLAYABLE on the visionOS client. Retry the same anonymous
            # player endpoint with the anonymous iOS producer client before falling back to yt-dlp.
            if isinstance(ps, dict) and ps.get('status') != 'OK':
                try:
                    alt = player_response(video_id, visitor, opener, 'ios_producer')
                except Fallback:
                    alt = None
                aps = (alt or {}).get('playabilityStatus') or {}
                if isinstance(aps, dict) and aps.get('status') == 'OK':
                    data = alt
                    used_alt = True
                elif not refreshed:
                    visitor = load_visitor(video_id, state_dir, opener, force=True)
                    refreshed = True
                    continue
            try:
                return build_fields(video_id, data, quality, portrait, skip_probe)
            except Fallback as be:
                if str(be) == 'restricted stream URLs' and not used_alt:
                    try:
                        alt = player_response(video_id, visitor, opener, 'ios_producer')
                    except Fallback:
                        alt = None
                    aps = (alt or {}).get('playabilityStatus') or {}
                    if isinstance(aps, dict) and aps.get('status') == 'OK':
                        try:
                            return build_fields(video_id, alt, quality, portrait, skip_probe)
                        except Fallback:
                            pass
                raise
        except Fallback as e:
            last = str(e)
            if last.startswith('http 400') or last.startswith('http 401') or last.startswith('http 403'):
                if not refreshed:
                    try:
                        visitor = load_visitor(video_id, state_dir, opener, force=True)
                        refreshed = True
                        continue
                    except Fallback as e2:
                        last = str(e2)
                break
            if last.startswith('playability') or last.startswith('bad json'):
                if not refreshed:
                    try:
                        visitor = load_visitor(video_id, state_dir, opener, force=True)
                        refreshed = True
                        continue
                    except Fallback as e2:
                        last = str(e2)
                break
            if last.startswith('network '):
                continue
            break
    raise Fallback(last)

def main():
    if len(sys.argv) < 3:
        print('usage: extract_fast.py <videoId> <quality> [stateDir] [portrait] [noprobe]', file=sys.stderr)
        return 2
    video_id = sys.argv[1]
    if not re.fullmatch(r'[A-Za-z0-9_-]{11}', video_id):
        return 2
    try:
        quality = int(sys.argv[2])
    except Exception:
        quality = 480
    state_dir = sys.argv[3] if len(sys.argv) > 3 else ''
    flags = sys.argv[4:]
    portrait = 'portrait' in flags
    skip_probe = 'noprobe' in flags
    try:
        lines = resolve(video_id, quality, state_dir, portrait, skip_probe)
    except Fallback as e:
        print('fallback: %s' % e, file=sys.stderr)
        return FALLBACK_EXIT
    sys.stdout.write('\n'.join(lines) + '\n')
    return 0

if __name__ == '__main__':
    sys.exit(main())
