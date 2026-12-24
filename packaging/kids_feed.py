#!/usr/bin/env python3
# BananaTube Kids feed helper: anonymous curated-channel feeds + local Kids history ranking.
# Kept as a small standalone helper so the device only imports the stdlib modules this path needs.
# Run with: python3 -B kids_feed.py <stateDir> <request.json> <out.tsv>
import gzip
import io
import json
import os
import queue
import re
import ssl
import sys
import threading
import time
import urllib.error
import urllib.request
import zlib

UA_BROWSER = 'Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36'
CLIENT_VERSION = '2.20261215.00.00'
VIDEO_RE = re.compile(r'^[A-Za-z0-9_-]{11}$')
CHANNEL_RE = re.compile(r'^UC[A-Za-z0-9_-]{22}$')


_SSL_CTX = None
_SSL_LOCK = threading.Lock()


def ssl_context():
    global _SSL_CTX
    if _SSL_CTX is None:
        with _SSL_LOCK:
            if _SSL_CTX is None:
                cafile = '/etc/ssl/certs/ca-certificates.crt'
                if os.path.exists(cafile):
                    _SSL_CTX = ssl.create_default_context(cafile=cafile)
                else:
                    _SSL_CTX = ssl.create_default_context()
    return _SSL_CTX


class HttpsOnlyRedirectHandler(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not isinstance(newurl, str) or not newurl.startswith('https://'):
            raise urllib.error.HTTPError(req.full_url, code, 'non-https redirect', headers, fp)
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def https_url_ok(url):
    if not isinstance(url, str) or len(url) > 8192 or not url.startswith('https://'):
        return False
    return all(33 <= ord(ch) < 127 and ch != '\\' for ch in url)




def clean_field(s, limit=500):
    if s is None:
        return ''
    s = str(s)
    out = []
    for ch in s:
        o = ord(ch)
        if o < 32 or o == 127:
            out.append(' ')
        else:
            out.append(ch)
    s = ''.join(out).replace('\t', ' ').strip()
    if len(s) > limit:
        s = s[:limit]
    return s



def valid_video_id(s):
    return isinstance(s, str) and bool(VIDEO_RE.match(s))


def valid_channel_id(s):
    return isinstance(s, str) and bool(CHANNEL_RE.match(s))




def decode_http_body(raw, encoding, limit):
    if len(raw) > limit:
        raise ValueError('response too large')
    if 'gzip' in (encoding or '').lower() or raw[:2] == b'\x1f\x8b':
        with gzip.GzipFile(fileobj=io.BytesIO(raw)) as gz:
            raw = gz.read(limit + 1)
        if len(raw) > limit:
            raise ValueError('response too large')
    return raw



def post_json(url, obj, timeout=9):
    if not https_url_ok(url):
        raise ValueError('non-https url')
    ctx = ssl_context()
    body = json.dumps(obj, separators=(',', ':')).encode('utf-8')
    req = urllib.request.Request(url, data=body, headers={
        'Content-Type': 'application/json', 'Accept': 'application/json', 'Accept-Encoding': 'gzip',
        'Accept-Language': 'en-US,en;q=0.9', 'User-Agent': UA_BROWSER,
        'Origin': 'https://www.youtube.com', 'Referer': 'https://www.youtube.com/',
    }, method='POST')
    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), HttpsOnlyRedirectHandler())
    with opener.open(req, timeout=timeout) as r:
        raw = r.read(4 * 1024 * 1024 + 1)
        enc = r.headers.get('Content-Encoding', '')
    raw = decode_http_body(raw, enc, 4 * 1024 * 1024)
    return json.loads(raw)



def walk_key(o, key):
    if isinstance(o, dict):
        for k, v in o.items():
            if k == key:
                yield v
            yield from walk_key(v, key)
    elif isinstance(o, list):
        for x in o:
            yield from walk_key(x, key)


def find_channel_id(obj, depth=0):
    if depth > 8:
        return ''
    if isinstance(obj, dict):
        for k, v in obj.items():
            if k in ('browseId', 'channelId') and isinstance(v, str) and valid_channel_id(v):
                return v
        for v in obj.values():
            r = find_channel_id(v, depth + 1)
            if r:
                return r
    elif isinstance(obj, list):
        for x in obj:
            r = find_channel_id(x, depth + 1)
            if r:
                return r
    return ''


def text_content(v):
    if not isinstance(v, dict):
        return ''
    if isinstance(v.get('content'), str):
        return v['content']
    if isinstance(v.get('simpleText'), str):
        return v['simpleText']
    return ''


def badge_duration(lv):
    for badge in walk_key(lv, 'thumbnailBadgeViewModel'):
        if isinstance(badge, dict):
            t = badge.get('text')
            if isinstance(t, str) and re.match(r'^\d{1,2}:\d{2}(?::\d{2})?$', t):
                return t
    return ''


def parse_lockup(lv, skip_id=''):
    if not isinstance(lv, dict):
        return None
    ct = lv.get('contentType')
    if ct and ct != 'LOCKUP_CONTENT_TYPE_VIDEO':
        return None
    vid = lv.get('contentId')
    if not valid_video_id(vid) or vid == skip_id:
        return None
    meta = lv.get('metadata')
    lmm = (meta or {}).get('lockupMetadataViewModel') if isinstance(meta, dict) else None
    if not isinstance(lmm, dict):
        return None
    title = text_content(lmm.get('title'))
    if not title:
        return None
    channel = ''
    views = ''
    published = ''
    md = lmm.get('metadata') if isinstance(lmm.get('metadata'), dict) else {}
    cm = md.get('contentMetadataViewModel') if isinstance(md, dict) else {}
    rows = cm.get('metadataRows') if isinstance(cm, dict) else None
    if isinstance(rows, list):
        for ri, row in enumerate(rows[:3]):
            if not isinstance(row, dict):
                continue
            parts = row.get('metadataParts') or []
            texts = []
            for part in parts:
                if isinstance(part, dict):
                    t = text_content(part.get('text'))
                    if t:
                        texts.append(t)
            if ri == 0 and texts:
                channel = texts[0]
            elif ri == 1:
                if texts:
                    views = texts[0]
                if len(texts) > 1:
                    published = texts[1]
    cid = find_channel_id(md) or find_channel_id(lmm)
    return {
        'videoId': vid, 'title': clean_field(title, 300), 'channel': clean_field(channel, 200),
        'channelId': cid, 'duration': badge_duration(lv), 'views': clean_field(views, 60),
        'published': clean_field(published, 80),
    }


def fetch_related(seed):
    ctx = {'client': {'clientName': 'WEB', 'clientVersion': CLIENT_VERSION, 'hl': 'en', 'gl': 'US'}}
    data = kids_post_json('https://www.youtube.com/youtubei/v1/next?prettyPrint=false',
                          {'context': ctx, 'videoId': seed}, timeout=KIDS_HTTP_TIMEOUT)
    out = []
    seen = set()
    try:
        for lv in walk_key(data, 'lockupViewModel'):
            item = parse_lockup(lv, skip_id=seed)
            if item and item['videoId'] not in seen:
                seen.add(item['videoId'])
                out.append(item)
                if len(out) >= 14:
                    break
    except Exception:
        pass
    return out


KIDS_FEED_MAX_SOURCES = 8
KIDS_FEED_MAX_RELATED = 2
KIDS_FEED_DEADLINE = 4.0
KIDS_HTTP_TIMEOUT = 4.0
KIDS_HTTP_ATTEMPTS = 2
KIDS_FEED_MAX_LIMIT = 60
KIDS_HISTORY_READ_LIMIT = 1000
KIDS_DURATION_RE = re.compile(r'^\d{1,2}:\d{2}(?::\d{2})?$')
KIDS_SAFE_ID_RE = re.compile(r'^[a-z0-9_-]{1,32}$')


def kids_post_json(url, obj, timeout=None):
    if timeout is None:
        timeout = KIDS_HTTP_TIMEOUT
    last = None
    for attempt in range(KIDS_HTTP_ATTEMPTS):
        try:
            return post_json(url, obj, timeout=timeout)
        except Exception as e:
            last = e
            if attempt + 1 < KIDS_HTTP_ATTEMPTS:
                time.sleep(0.15)
    raise last


def kids_valid_duration(s):
    return isinstance(s, str) and bool(KIDS_DURATION_RE.match(s.strip()))


def kids_text_runs(v):
    if not isinstance(v, dict):
        return ''
    if isinstance(v.get('simpleText'), str):
        return v['simpleText']
    runs = v.get('runs')
    if isinstance(runs, list):
        return ''.join((r.get('text') or '') for r in runs if isinstance(r, dict) and isinstance(r.get('text'), str))
    if isinstance(v.get('content'), str):
        return v['content']
    return ''


def kids_web_context():
    return {'client': {'clientName': 'WEB', 'clientVersion': CLIENT_VERSION, 'hl': 'en', 'gl': 'US'}}


def kids_parse_video_renderer(vr):
    if not isinstance(vr, dict):
        return None
    vid = vr.get('videoId')
    if not valid_video_id(vid):
        return None
    title = kids_text_runs(vr.get('title')).strip()
    if not title or '#short' in title.lower():
        return None
    dur = kids_text_runs(vr.get('lengthText')).strip()
    if not kids_valid_duration(dur):
        return None
    cid = find_channel_id(vr.get('ownerText')) or find_channel_id(vr.get('longBylineText')) or find_channel_id(vr)
    if not valid_channel_id(cid):
        return None
    ch = kids_text_runs(vr.get('ownerText')) or kids_text_runs(vr.get('longBylineText')) or kids_text_runs(vr.get('shortBylineText'))
    return {
        'videoId': vid, 'title': clean_field(title, 300), 'channel': clean_field(ch, 200),
        'channelId': cid, 'duration': dur, 'views': clean_field(kids_text_runs(vr.get('viewCountText')), 60),
        'published': clean_field(kids_text_runs(vr.get('publishedTimeText')), 80),
    }


def kids_lockup_texts(lv):
    out = []
    lmm = ((lv.get('metadata') or {}).get('lockupMetadataViewModel') or {}) if isinstance(lv, dict) else {}
    md = lmm.get('metadata') if isinstance(lmm, dict) else {}
    cm = md.get('contentMetadataViewModel') if isinstance(md, dict) else {}
    rows = cm.get('metadataRows') if isinstance(cm, dict) else None
    if not isinstance(rows, list):
        return out
    for row in rows[:3]:
        if not isinstance(row, dict):
            continue
        for part in (row.get('metadataParts') or [])[:6]:
            if not isinstance(part, dict):
                continue
            t = kids_text_runs(part.get('text'))
            if not t:
                continue
            t = t.strip()
            if t:
                out.append(t)
    return out


def kids_parse_channel_lockup(lv, cid, cname):
    if not isinstance(lv, dict):
        return None
    ct = lv.get('contentType')
    if ct and ct != 'LOCKUP_CONTENT_TYPE_VIDEO':
        return None
    vid = lv.get('contentId')
    if not valid_video_id(vid):
        return None
    lmm = ((lv.get('metadata') or {}).get('lockupMetadataViewModel') or {})
    if not isinstance(lmm, dict):
        return None
    title = kids_text_runs(lmm.get('title')).strip()
    if not title or '#short' in title.lower():
        return None
    dur = badge_duration(lv).strip()
    if not kids_valid_duration(dur):
        return None
    views = ''
    published = ''
    for t in kids_lockup_texts(lv):
        tl = t.lower()
        if not views and ('view' in tl or 'watching' in tl):
            views = t
        elif not published and ('ago' in tl or 'streamed' in tl or 'premier' in tl):
            published = t
    return {
        'videoId': vid, 'title': clean_field(title, 300), 'channel': clean_field(cname or cid, 200),
        'channelId': cid, 'duration': dur, 'views': clean_field(views, 60),
        'published': clean_field(published, 80),
    }


def kids_fetch_channel(channel_id):
    if not valid_channel_id(channel_id):
        return None
    body = {'context': kids_web_context(), 'browseId': channel_id, 'params': 'EgZ2aWRlb3PyBgQKAjoA'}
    data = kids_post_json('https://www.youtube.com/youtubei/v1/browse?prettyPrint=false', body, timeout=KIDS_HTTP_TIMEOUT)
    name = ''
    for key in ('channelMetadataRenderer', 'microformatDataRenderer'):
        for v in walk_key(data, key):
            if isinstance(v, dict):
                for f in ('title', 'channelTitle'):
                    if isinstance(v.get(f), str) and v[f].strip():
                        name = v[f].strip()
                        break
            if name:
                break
        if name:
            break
    if not name:
        name = channel_id
    items = []
    seen = set()
    for lv in walk_key(data, 'lockupViewModel'):
        it = kids_parse_channel_lockup(lv, channel_id, name)
        if it and it['videoId'] not in seen:
            seen.add(it['videoId'])
            items.append(it)
            if len(items) >= 30:
                break
    return name, items


def kids_fetch_search(query, allowed):
    data = kids_post_json('https://www.youtube.com/youtubei/v1/search?prettyPrint=false',
                          {'context': kids_web_context(), 'query': query}, timeout=KIDS_HTTP_TIMEOUT)
    out = []
    seen = set()
    for vr in walk_key(data, 'videoRenderer'):
        it = kids_parse_video_renderer(vr)
        if it and it['channelId'] in allowed and it['videoId'] not in seen:
            seen.add(it['videoId'])
            out.append(it)
            if len(out) >= 24:
                break
    if len(out) < 24:
        for lv in walk_key(data, 'lockupViewModel'):
            it = parse_lockup(lv)
            if not it:
                continue
            cid = it.get('channelId') or ''
            vid = it.get('videoId') or ''
            title = it.get('title') or ''
            dur = it.get('duration') or ''
            if not valid_video_id(vid) or not valid_channel_id(cid) or cid not in allowed or vid in seen:
                continue
            if not kids_valid_duration(dur) or '#short' in title.lower():
                continue
            seen.add(vid)
            out.append({
                'videoId': vid, 'title': clean_field(title, 300), 'channel': clean_field(it.get('channel', ''), 200),
                'channelId': cid, 'duration': dur, 'views': clean_field(it.get('views', ''), 60),
                'published': clean_field(it.get('published', ''), 80),
            })
            if len(out) >= 24:
                break
    return out


def kids_fetch_related(seed, allowed):
    out = []
    seen = set()
    for it in fetch_related(seed):
        if not isinstance(it, dict):
            continue
        vid = it.get('videoId') or ''
        cid = it.get('channelId') or ''
        title = it.get('title') or ''
        dur = it.get('duration') or ''
        if not valid_video_id(vid) or vid in seen or not valid_channel_id(cid) or cid not in allowed:
            continue
        if not kids_valid_duration(dur) or '#short' in title.lower():
            continue
        seen.add(vid)
        out.append({
            'videoId': vid, 'title': clean_field(title, 300), 'channel': clean_field(it.get('channel', ''), 200),
            'channelId': cid, 'duration': dur, 'views': clean_field(it.get('views', ''), 60),
            'published': clean_field(it.get('published', ''), 80),
        })
        if len(out) >= 16:
            break
    return out


def kids_load_history(state_dir):
    out = []
    path = os.path.join(state_dir, 'kids_history.tsv')
    try:
        with open(path, 'r', encoding='utf-8', errors='replace') as f:
            for n, line in enumerate(f):
                if n > KIDS_HISTORY_READ_LIMIT:
                    break
                line = line.strip('\r\n')
                if not line or line.startswith('#'):
                    continue
                p = line.split('\t')
                if len(p) < 7:
                    continue
                vid = p[0]
                if not valid_video_id(vid):
                    continue
                cid = p[1] if valid_channel_id(p[1]) else ''
                cat = p[2] if KIDS_SAFE_ID_RE.match(p[2]) else ''
                try:
                    lvl = int(p[3])
                    at = int(float(p[4]))
                    watched = max(0, int(float(p[5])))
                    dur = max(0, int(float(p[6])))
                except Exception:
                    continue
                if lvl < 0 or lvl > 2 or at <= 0:
                    continue
                out.append({'videoId': vid, 'channelId': cid, 'categoryId': cat, 'level': lvl,
                            'at': at, 'watched': watched, 'duration': dur})
    except Exception:
        pass
    return out


def kids_load_request(path):
    with open(path, 'r', encoding='utf-8', errors='replace') as f:
        raw = f.read(256 * 1024 + 1)
    if len(raw) > 256 * 1024:
        raise ValueError('request too large')
    req = json.loads(raw)
    if not isinstance(req, dict):
        raise ValueError('request must be an object')
    return req


def kids_clean_id(s):
    return s if isinstance(s, str) and KIDS_SAFE_ID_RE.match(s) else ''


def kids_prepare_request(req):
    allowed = []
    seen_allowed = set()
    for cid in (req.get('allowed') or [])[:512]:
        if valid_channel_id(cid) and cid not in seen_allowed:
            seen_allowed.add(cid)
            allowed.append(cid)
    allowed_set = set(allowed)
    if not allowed_set:
        raise ValueError('no trusted channels')
    try:
        level = int(req.get('level', 0))
        nonce = int(req.get('nonce', 0))
        limit = int(req.get('limit', 40))
    except Exception:
        raise ValueError('bad numbers')
    level = max(0, min(2, level))
    limit = max(4, min(KIDS_FEED_MAX_LIMIT, limit))
    mode = 'category' if req.get('mode') == 'category' else 'recommended'
    active = kids_clean_id(req.get('category', ''))
    categories = []
    seen_cat = set()
    for c in (req.get('categories') or [])[:24]:
        if not isinstance(c, dict):
            continue
        cid = kids_clean_id(c.get('id', ''))
        if not cid or cid in seen_cat:
            continue
        seen_cat.add(cid)
        name = clean_field(c.get('name', cid), 60)
        buckets = []
        for b in (c.get('buckets') or [])[:12]:
            if not isinstance(b, dict):
                continue
            label = clean_field(b.get('label', ''), 80) or name
            chans = []
            for ch in (b.get('channels') or [])[:8]:
                if valid_channel_id(ch) and ch in allowed_set and ch not in chans:
                    chans.append(ch)
            queries = []
            for q in (b.get('queries') or [])[:4]:
                if isinstance(q, str) and q.strip() and len(q) <= 96:
                    q = clean_field(q, 96)
                    if q and q not in queries:
                        queries.append(q)
            search_only = b.get('searchOnly') in (True, 1)
            if (queries if search_only else (chans or queries)):
                buckets.append({'label': label, 'channels': chans, 'queries': queries,
                                'searchOnly': search_only})
        if buckets:
            categories.append({'id': cid, 'name': name, 'buckets': buckets})
    if not categories:
        raise ValueError('no categories')
    if mode == 'category' and not any(c['id'] == active for c in categories):
        raise ValueError('active category missing')
    return {'allowed': allowed_set, 'level': level, 'nonce': nonce, 'limit': limit,
            'mode': mode, 'active': active, 'categories': categories}


def kids_write_feed(out_path, rows, header):
    tmp = out_path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
        f.write('# ' + header + '\n')
        for r in rows:
            f.write('\t'.join([
                r['videoId'], clean_field(r.get('title', ''), 300), clean_field(r.get('channel', ''), 200),
                r['channelId'], r.get('duration', ''), clean_field(r.get('views', ''), 60),
                clean_field(r.get('published', ''), 80), r.get('category_id', ''), clean_field(r.get('group', ''), 80),
            ]) + '\n')
    os.replace(tmp, out_path)


def build_kids_feed(state_dir, request_path, out_path):
    req = kids_prepare_request(kids_load_request(request_path))
    allowed = req['allowed']
    level = req['level']
    nonce = req['nonce']
    limit = req['limit']
    mode = req['mode']
    active = req['active']
    categories = req['categories']
    now = int(time.time())

    hist = kids_load_history(state_dir)
    hist = [h for h in hist if h['level'] == level]
    hist.sort(key=lambda h: -h['at'])
    channel_aff = {}
    category_aff = {}
    for h in hist:
        age_days = max(0.0, (now - h['at']) / 86400.0)
        if age_days > 90.0:
            continue
        decay = 0.5 ** (age_days / 14.0)
        comp = 0.45
        if h['duration'] > 0:
            comp = 0.25 + 0.75 * max(0.0, min(1.0, h['watched'] / float(h['duration'])))
        w = decay * comp
        if h['channelId']:
            channel_aff[h['channelId']] = channel_aff.get(h['channelId'], 0.0) + w
        if h['categoryId'] and h['categoryId'] not in ('search', 'recommended'):
            category_aff[h['categoryId']] = category_aff.get(h['categoryId'], 0.0) + w
    if channel_aff:
        cmax = max(channel_aff.values())
        if cmax > 0:
            channel_aff = {k: min(1.0, v / cmax) for k, v in channel_aff.items()}
    if category_aff:
        kmax = max(category_aff.values())
        if kmax > 0:
            category_aff = {k: min(1.0, v / kmax) for k, v in category_aff.items()}
    watched_recent = set()
    for h in hist:
        if now - h['at'] <= 30 * 86400 and len(watched_recent) < 80:
            watched_recent.add(h['videoId'])

    def unit(*parts):
        return (zlib.crc32(('|'.join(str(x) for x in parts)).encode('utf-8')) & 0xffffffff) / 4294967295.0

    # Seeds for Watch-Next style related items (recent, distinct channels/categories when possible).
    seeds_all = []
    seen_seed_vid = set()
    for h in hist[:160]:
        vid = h['videoId']
        if vid in seen_seed_vid:
            continue
        seen_seed_vid.add(vid)
        seeds_all.append((vid, h['categoryId'], h['channelId']))
    if mode == 'category':
        seeds_all = [s for s in seeds_all if s[1] == active]
    picked_seeds = []
    used_seed_ch = set()
    for vid, cat, ch in seeds_all:
        if ch and ch in used_seed_ch:
            continue
        picked_seeds.append((vid, cat, ch))
        if ch:
            used_seed_ch.add(ch)
        if len(picked_seeds) >= KIDS_FEED_MAX_RELATED:
            break
    if len(picked_seeds) < KIDS_FEED_MAX_RELATED:
        for vid, cat, ch in seeds_all:
            if vid in [x[0] for x in picked_seeds]:
                continue
            picked_seeds.append((vid, cat, ch))
            if len(picked_seeds) >= KIDS_FEED_MAX_RELATED:
                break

    # Groups are (category, bucket). Each group has channels, optional queries and metadata.
    groups = {}
    group_order = []
    channel_to_group = {}

    def register_group(cat, bi, bucket):
        gkey = '%s|%d' % (cat['id'], bi)
        chans = set(bucket['channels'])
        groups[gkey] = {
            'key': gkey, 'category': cat['id'], 'label': bucket['label'],
            'channels': chans, 'queries': bucket['queries'],
        }
        group_order.append(gkey)
        for cid in bucket['channels']:
            channel_to_group.setdefault(cid, gkey)
        return gkey

    active_cat = None
    if mode == 'category':
        for c in categories:
            if c['id'] == active:
                active_cat = c
                break
        for bi, b in enumerate(active_cat['buckets']):
            register_group(active_cat, bi, b)
    else:
        for c in categories:
            for bi, b in enumerate(c['buckets']):
                register_group(c, bi, b)

    # Task planning. A task fetches either a channel upload feed, a search query, or related list.
    tasks = {}
    task_order = []

    def add_fetch_task(kind, key, allowed_set, group_keys):
        if kind == 'search':
            tkey = (kind, key, tuple(sorted(allowed_set)))
        else:
            tkey = (kind, key, ())
        if not group_keys and kind != 'related':
            return False
        if tkey in tasks:
            tasks[tkey]['groups'].update(group_keys)
            return True
        if kind != 'related' and len([t for t in task_order if tasks[t]['kind'] != 'related']) >= KIDS_FEED_MAX_SOURCES:
            return False
        tasks[tkey] = {'kind': kind, 'key': key, 'allowed': set(allowed_set),
                       'groups': set(group_keys), 'seed_cat': ''}
        task_order.append(tkey)
        return True

    if mode == 'category':
        # Round-robin across the category buckets (rotated by nonce), skip direct channel feeds
        # for search-only buckets, and rotate each bucket's source list.
        bucket_order = list(enumerate(active_cat['buckets']))
        if len(bucket_order) > 1:
            bucket_order.sort(key=lambda item: unit(nonce, 'bucket', active_cat['id'], item[0]))
        bucket_queues = []
        for bi, b in bucket_order:
            srcs = []
            if not b.get('searchOnly'):
                for cid in b['channels']:
                    srcs.append(('channel', cid, {cid}))
            for q in b['queries']:
                srcs.append(('search', q, set(b['channels']) if b['channels'] else allowed))
            if srcs:
                off = (nonce + bi * 3) % len(srcs)
                bucket_queues.append((bi, srcs[off:] + srcs[:off]))
            else:
                bucket_queues.append((bi, []))
        progress = True
        while progress:
            progress = False
            for bi, q in bucket_queues:
                if not q:
                    continue
                kind, key, aset = q.pop(0)
                if aset & allowed:
                    gkey = '%s|%d' % (active_cat['id'], bi)
                    if add_fetch_task(kind, key, aset & allowed, [gkey]):
                        progress = True
                if len(task_order) >= KIDS_FEED_MAX_SOURCES:
                    break
            if len(task_order) >= KIDS_FEED_MAX_SOURCES:
                break
    else:
        # One source per selected category, then spend leftover source budget on additional
        # channels/queries from the selected categories (so few categories still fill the feed).
        cat_sources = []
        for c in categories:
            srcs = []
            for bi, b in enumerate(c['buckets']):
                gkey = '%s|%d' % (c['id'], bi)
                if not b.get('searchOnly'):
                    for cid in b['channels']:
                        srcs.append({'kind': 'channel', 'key': cid, 'allowed': {cid},
                                     'group': gkey, 'channel': cid})
                for q in b['queries']:
                    aset = (set(b['channels']) if b['channels'] else allowed) & allowed
                    srcs.append({'kind': 'search', 'key': q, 'allowed': aset,
                                 'group': gkey, 'channel': ''})
            if srcs:
                cat_sources.append((c, srcs))

        def cat_score(c, srcs):
            chaff = max([channel_aff.get(cid, 0.0) for cid in
                         (x['channel'] for x in srcs if x['channel'])] or [0.0])
            return 1.0 + 2.2 * category_aff.get(c['id'], 0.0) + 0.8 * chaff + \
                0.85 * unit(nonce, 'cat', c['id'])

        ordered_cats = sorted(cat_sources, key=lambda cs: -cat_score(*cs))
        chosen_cats = ordered_cats[:KIDS_FEED_MAX_SOURCES]

        def src_score(s):
            aff = channel_aff.get(s['channel'], 0.0) if s['channel'] else 0.0
            return 0.8 + 2.0 * aff + 1.35 * unit(nonce, 'src', s['group'], s['kind'], s['key'])

        for c, srcs in chosen_cats:
            ordered_src = sorted(srcs, key=lambda s: -src_score(s))
            for s in ordered_src:
                if s['allowed'] & allowed and add_fetch_task(s['kind'], s['key'], s['allowed'] & allowed, [s['group']]):
                    break
        # Extra sources when fewer categories are selected than the budget.
        if len(task_order) < KIDS_FEED_MAX_SOURCES:
            extras = []
            for c, srcs in chosen_cats:
                for s in srcs:
                    extras.append((src_score(s), s))
            extras.sort(key=lambda x: -x[0])
            for _, s in extras:
                if len(task_order) >= KIDS_FEED_MAX_SOURCES:
                    break
                add_fetch_task(s['kind'], s['key'], s['allowed'] & allowed, [s['group']])

    # Related items: filter to the active category's channels in category mode, and map to
    # matching groups in recommended mode.
    for vid, cat, ch in picked_seeds:
        if len([t for t in task_order if tasks[t]['kind'] == 'related']) >= KIDS_FEED_MAX_RELATED:
            break
        aset = allowed
        if mode == 'category':
            aset = set()
            for b in active_cat['buckets']:
                aset.update(b['channels'])
            aset &= allowed
            if not aset:
                continue
        before = len(tasks)
        if add_fetch_task('related', vid, aset, []):
            for tk in task_order[before:]:
                tasks[tk]['seed_cat'] = cat or ''

    def call_task(t):
        try:
            if t['kind'] == 'channel':
                got = kids_fetch_channel(t['key'])
                if got is None:
                    return None
                name, items = got
                return {'channel_name': name, 'items': items}
            if t['kind'] == 'search':
                items = kids_fetch_search(t['key'], t['allowed'])
                return {'items': items}
            items = kids_fetch_related(t['key'], t['allowed'])
            return {'items': items}
        except Exception:
            return None

    results = {}
    fetch_keys = [tk for tk in task_order if tasks[tk]['kind'] != 'related']
    related_keys = [tk for tk in task_order if tasks[tk]['kind'] == 'related']
    # Run every source in a daemon thread and return as soon as all finish or the short hard deadline
    # is reached; a slow/blocked YouTube request can never hold the whole Kids feed open.
    pending = set(task_order)
    result_queue = queue.Queue()
    for tk in task_order:
        def worker(key=tk):
            result_queue.put((key, call_task(tasks[key])))
        threading.Thread(target=worker, daemon=True).start()
    deadline = time.monotonic() + KIDS_FEED_DEADLINE
    ok_count = 0
    fail_count = 0
    while pending:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        try:
            tk, res = result_queue.get(timeout=remaining)
        except queue.Empty:
            break
        if tk not in pending:
            continue
        pending.remove(tk)
        if res is None:
            fail_count += 1
        else:
            ok_count += 1
            results[tk] = res
    fail_count += len(pending)
    if task_order and ok_count == 0:
        raise RuntimeError('Kids feed sources unavailable')

    # Candidate storage per group (videoId -> item with score), preserving per-channel lists.
    group_cands = {g: {} for g in groups}

    def add_candidate(gkey, item, base):
        g = groups.get(gkey)
        if not g:
            return
        vid = item.get('videoId')
        cid = item.get('channelId')
        if not valid_video_id(vid) or not valid_channel_id(cid) or cid not in allowed:
            return
        if g['channels'] and cid not in g['channels']:
            return
        cur = group_cands[gkey].get(vid)
        if cur is None or base > cur['_base']:
            cand = dict(item)
            cand['_base'] = base
            cand['_group'] = gkey
            group_cands[gkey][vid] = cand

    for tk in fetch_keys:
        t = tasks[tk]
        res = results.get(tk) or {}
        items = res.get('items') or []
        if t['kind'] == 'channel':
            for idx, it in enumerate(items):
                base = 5.0 - min(4.0, idx * 0.12)
                for gkey in t['groups']:
                    add_candidate(gkey, it, base)
        else:
            for idx, it in enumerate(items):
                if it.get('channelId') not in t['allowed']:
                    continue
                base = 5.0 - min(4.0, idx * 0.22)
                for gkey in t['groups']:
                    add_candidate(gkey, it, base)

    # Related items: route to a matching group or a synthetic "related" group.
    related_candidates = {}
    for tk in related_keys:
        t = tasks[tk]
        res = results.get(tk) or {}
        for idx, it in enumerate(res.get('items') or []):
            cid = it.get('channelId')
            if cid not in allowed:
                continue
            gkey = channel_to_group.get(cid)
            if mode == 'category':
                if not gkey:
                    continue
            base = 6.0 - min(3.5, idx * 0.25)
            if gkey and gkey in groups:
                add_candidate(gkey, it, base)
            else:
                # synthetic related group
                s = related_candidates.get(cid)
                if s is None:
                    s = dict(it)
                    s['_base'] = base
                    s['_group'] = 'related'
                    s['category_id'] = t.get('seed_cat') or 'recommended'
                    related_candidates[it['videoId']] = s
                elif base > s['_base']:
                    s['_base'] = base
    if related_candidates:
        gkey = 'related'
        groups[gkey] = {'key': gkey, 'category': 'recommended', 'label': 'More like this',
                        'channels': set(c['channelId'] for c in related_candidates.values()), 'queries': []}
        group_order.append(gkey)
        group_cands[gkey] = {}
        for vid, c in related_candidates.items():
            c['category_id'] = 'recommended'
            group_cands[gkey][vid] = c

    # Score and organize each non-empty group by channel.
    group_state = {}
    for gkey in group_order:
        g = groups[gkey]
        cands = list(group_cands.get(gkey, {}).values())
        if not cands:
            continue
        by_ch = {}
        for c in cands:
            vid = c['videoId']
            cid = c['channelId']
            score = c['_base'] + 3.2 * channel_aff.get(cid, 0.0) + 1.5 * category_aff.get(g['category'], 0.0)
            score += 1.25 * unit(nonce, 'pick', gkey, vid)
            c['score'] = score
            c['category_id'] = g['category']
            c['watched'] = vid in watched_recent
            by_ch.setdefault(cid, []).append(c)
        for cid in by_ch:
            by_ch[cid].sort(key=lambda x: (1 if x['watched'] else 0, -x['score'], x['videoId']))
        total = sum(len(v) for v in by_ch.values())
        max_aff = max([channel_aff.get(cid, 0.0) for cid in by_ch] or [0.0])
        group_state[gkey] = {
            'group': g, 'queues': by_ch, 'pos': {cid: 0 for cid in by_ch},
            'local_taken': {cid: 0 for cid in by_ch}, 'total': total,
            'weight': 0.55 + 1.8 * category_aff.get(g['category'], 0.0) + 0.9 * max_aff,
            'order': (1.0 * unit(nonce, 'ord', gkey) + 0.7 * category_aff.get(g['category'], 0.0) +
                      0.45 * max_aff),
        }

    used_videos = set()
    global_chan = {}

    def take_group(gkey, chan_cap):
        st = group_state.get(gkey)
        if not st:
            return None
        best = None
        best_key = None
        best_cid = None
        for cid, q in st['queues'].items():
            i = st['pos'][cid]
            while i < len(q) and q[i]['videoId'] in used_videos:
                i += 1
            st['pos'][cid] = i
            if i >= len(q):
                continue
            if chan_cap is not None and global_chan.get(cid, 0) >= chan_cap:
                continue
            cand = q[i]
            key = (st['local_taken'][cid], -cand['score'], global_chan.get(cid, 0))
            if best_key is None or key < best_key:
                best_key = key
                best = cand
                best_cid = cid
        if best is None:
            return None
        st['pos'][best_cid] += 1
        st['local_taken'][best_cid] += 1
        used_videos.add(best['videoId'])
        global_chan[best_cid] = global_chan.get(best_cid, 0) + 1
        best['group'] = st['group']['label']
        return best

    out = []
    active_groups = [gkey for gkey in group_order if gkey in group_state]
    if active_groups:
        ordered = sorted(active_groups, key=lambda gk: -group_state[gk]['order'])
        if mode == 'category':
            while len(out) < limit:
                progressed = False
                for gk in ordered:
                    if len(out) >= limit:
                        break
                    c = take_group(gk, None)
                    if c:
                        out.append(c)
                        progressed = True
                if not progressed:
                    break
        else:
            n = len(ordered)
            if n <= limit:
                quotas = {gk: 1 for gk in ordered}
                remaining = limit - n
                cap = max(4, (limit * 2 + 4) // 5)
                while remaining > 0:
                    best_gk = None
                    best_val = None
                    for gk in ordered:
                        if quotas[gk] >= cap or quotas[gk] >= group_state[gk]['total']:
                            continue
                        val = group_state[gk]['weight'] / (quotas[gk] + 0.5)
                        if best_val is None or val > best_val:
                            best_val = val
                            best_gk = gk
                    if best_gk is None:
                        break
                    quotas[best_gk] += 1
                    remaining -= 1
                picks = {gk: 0 for gk in ordered}
                chan_cap = max(6, limit // 4)
                while len(out) < limit:
                    progressed = False
                    for gk in ordered:
                        if len(out) >= limit:
                            break
                        if picks[gk] >= quotas[gk]:
                            continue
                        c = take_group(gk, chan_cap)
                        if c:
                            out.append(c)
                            picks[gk] += 1
                            progressed = True
                        else:
                            quotas[gk] = picks[gk]
                    if len(out) >= limit:
                        break
                    if progressed:
                        continue
                    # Re-distribute leftover picks when groups are exhausted/capped.
                    for gk in ordered:
                        if len(out) >= limit:
                            break
                        c = take_group(gk, chan_cap)
                        if c:
                            out.append(c)
                            picks[gk] += 1
                            progressed = True
                    if not progressed:
                        break
            else:
                for gk in ordered[:limit]:
                    c = take_group(gk, max(4, limit // 8))
                    if c:
                        out.append(c)

    header = 'built=%d mode=%s level=%d category=%s items=%d tasks=%d groups=%d history=%d ok=%d fail=%d' % (
        now, mode, level, active or '-', len(out), len(task_order), len(active_groups), len(hist), ok_count, fail_count)
    kids_write_feed(out_path, out, header)
    return {'items': len(out), 'tasks': len(task_order), 'groups': len(active_groups), 'history': len(hist),
            'ok': ok_count, 'failed': fail_count}



def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if args and args[0] == 'kids':
        args = args[1:]
    if len(args) < 3:
        print('usage: kids_feed.py <stateDir> <request.json> <out.tsv>', file=sys.stderr)
        return 2
    try:
        res = build_kids_feed(args[0], args[1], args[2])
        sys.stdout.write(json.dumps(res) + '\n')
        sys.stdout.flush()
        return 0
    except Exception as e:
        print('kids feed failed: %s' % e, file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())
