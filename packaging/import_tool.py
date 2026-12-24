#!/usr/bin/env python3
# BananaTube local profile helper: Google Takeout import uploader/parser and anonymous For You builder.
# Everything stays on the device. Run with: python3 -B import_tool.py <mode> ...
import concurrent.futures
import codecs
import csv
import datetime
import gzip
import html
import http.server
import io
import json
import os
import re
import secrets
import socket
import ssl
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET
import zipfile

UA_BROWSER = 'Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36'
CLIENT_VERSION = '2.20261215.00.00'
MAX_UPLOAD = 48 * 1024 * 1024
MAX_ENTRY = 256 * 1024 * 1024
MAX_CSV = 8 * 1024 * 1024
MAX_JSON = 32 * 1024 * 1024
MAX_HTML = 40 * 1024 * 1024
MAX_HTML_STREAM = 256 * 1024 * 1024
MAX_TOTAL_READ = 300 * 1024 * 1024
MAX_ZIP_ENTRIES = 20000
MAX_DRAIN = 256 * 1024 * 1024
MAX_SESSION_UPLOADS = 20
MAX_SUBS = 5000
MAX_HISTORY = 5000
VIDEO_RE = re.compile(r'^[A-Za-z0-9_-]{11}$')
CHANNEL_RE = re.compile(r'^UC[A-Za-z0-9_-]{22}$')
CHANNEL_IN_TEXT_RE = re.compile(r'UC[A-Za-z0-9_-]{22}')

# ---------------------------------------------------------------------------
# shared helpers
# ---------------------------------------------------------------------------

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


def clean_status_text(s, limit=300):
    if s is None:
        return ''
    s = str(s).replace('\r', ' ').replace('\n', ' ').replace('\t', ' ')
    s = ''.join(ch for ch in s if ord(ch) >= 32 and ord(ch) != 127)
    s = ' '.join(s.split())
    return s[:limit]


def valid_video_id(s):
    return isinstance(s, str) and bool(VIDEO_RE.match(s))


def valid_channel_id(s):
    return isinstance(s, str) and bool(CHANNEL_RE.match(s))


def video_id_from_url(url):
    if not isinstance(url, str) or not url:
        return ''
    u = html.unescape(url.strip())
    try:
        p = urllib.parse.urlparse(u)
    except Exception:
        return ''
    host = (p.hostname or '').lower()
    if host.startswith('www.'):
        host = host[4:]
    if host == 'youtu.be':
        vid = p.path.strip('/').split('/')[0]
        return vid if valid_video_id(vid) else ''
    if host not in ('youtube.com', 'm.youtube.com', 'music.youtube.com', 'youtube-nocookie.com', 'www.youtube-nocookie.com'):
        return ''
    if p.path.startswith('/shorts/') or p.path.startswith('/embed/') or p.path.startswith('/live/'):
        parts = [x for x in p.path.split('/') if x]
        vid = parts[1] if len(parts) > 1 else ''
        return vid if valid_video_id(vid) else ''
    qs = urllib.parse.parse_qs(p.query)
    vid = (qs.get('v') or [''])[0]
    return vid if valid_video_id(vid) else ''


def channel_id_from_url(url):
    if not isinstance(url, str) or not url:
        return ''
    u = html.unescape(url)
    m = CHANNEL_IN_TEXT_RE.search(u)
    return m.group(0) if m else ''


def parse_iso_epoch(s):
    if not isinstance(s, str) or not s.strip():
        return 0
    t = s.strip()
    try:
        if t.endswith('Z') or t.endswith('z'):
            t = t[:-1] + '+00:00'
        d = datetime.datetime.fromisoformat(t)
        if d.tzinfo is None:
            d = d.replace(tzinfo=datetime.timezone.utc)
        return int(d.timestamp())
    except Exception:
        return 0


def fmt_epoch(epoch):
    try:
        d = datetime.datetime.fromtimestamp(int(epoch), datetime.timezone.utc)
        return d.strftime('%b %d, %Y')
    except Exception:
        return ''


def fmt_relative(epoch):
    if not epoch:
        return ''
    days = int(max(0, time.time() - epoch) // 86400)
    if days <= 0:
        return 'Today'
    if days == 1:
        return '1 day ago'
    if days < 30:
        return '%d days ago' % days
    if days < 365:
        return '%d months ago' % max(1, days // 30)
    return '%d years ago' % max(1, days // 365)


def fmt_count(n):
    try:
        n = int(n)
    except Exception:
        return ''
    if n >= 1000000000:
        return ('%.1fB' % (n / 1000000000.0)).replace('.0B', 'B')
    if n >= 1000000:
        return ('%.1fM' % (n / 1000000.0)).replace('.0M', 'M')
    if n >= 1000:
        return ('%.1fK' % (n / 1000.0)).replace('.0K', 'K')
    return str(n)


def strip_tags(s):
    return html.unescape(re.sub(r'<[^>]*>', '', s or '')).strip()


# ---------------------------------------------------------------------------
# Takeout parsing
# ---------------------------------------------------------------------------

def parse_subs_csv(raw):
    if isinstance(raw, (bytes, bytearray)) and len(raw) > MAX_CSV:
        return []
    text = raw.decode('utf-8-sig', 'replace') if isinstance(raw, (bytes, bytearray)) else str(raw)
    if len(text) > MAX_CSV or not text.strip():
        return []
    out = []
    seen = set()
    try:
        rows = list(csv.reader(io.StringIO(text)))
    except Exception:
        rows = []
    for row in rows:
        if len(row) < 2:
            continue
        joined = ' '.join(row[:2])
        cid = ''
        for cell in row[:2]:
            c = channel_id_from_url(cell)
            if c:
                cid = c
                break
        if not cid:
            m = CHANNEL_IN_TEXT_RE.search(joined)
            if m:
                cid = m.group(0)
        if not cid or cid in seen:
            continue
        seen.add(cid)
        url = ''
        title = ''
        if len(row) >= 3:
            url = clean_field(row[1], 300) if 'http' in row[1] else ''
            title = clean_field(row[2], 200) or clean_field(row[1], 200) or cid
        else:
            # accept a simple two-column channelId,title file too
            for cell in row:
                c = clean_field(cell, 300)
                if 'http' in c and not url:
                    url = c
                elif c and c != cid and not title and not channel_id_from_url(c):
                    title = clean_field(c, 200)
            if not title:
                title = cid
        out.append((cid, title, url))
        if len(out) >= MAX_SUBS:
            break
    return out


def parse_history_json(raw):
    if isinstance(raw, (bytes, bytearray)) and len(raw) > MAX_JSON:
        return None
    text = raw.decode('utf-8-sig', 'replace') if isinstance(raw, (bytes, bytearray)) else str(raw)
    if len(text) > MAX_JSON:
        return None
    try:
        data = json.loads(text)
    except Exception:
        return None
    if not isinstance(data, list):
        return None
    recognized = False
    by_id = {}
    order = 0
    for item in data:
        if not isinstance(item, dict):
            continue
        if 'titleUrl' in item or 'activityControls' in item or 'subtitles' in item:
            recognized = True
        details = item.get('details')
        if isinstance(details, list):
            dt = ' '.join(str(d.get('name', '')) if isinstance(d, dict) else str(d) for d in details).lower()
            if 'ads' in dt or '広告' in dt or 'anúncio' in dt or 'publicidad' in dt or 'anzeige' in dt:
                continue
        url = item.get('titleUrl') or ''
        vid = video_id_from_url(url)
        if not vid:
            continue
        title = item.get('title') or ''
        if not isinstance(title, str):
            title = ''
        title = re.sub(r'^Watched\s+', '', title, count=1, flags=re.I).strip()
        if title.startswith('http://') or title.startswith('https://'):
            title = ''
        channel = ''
        channel_id = ''
        subtitles = item.get('subtitles')
        if isinstance(subtitles, list) and subtitles:
            s0 = subtitles[0] if isinstance(subtitles[0], dict) else {}
            channel = clean_field(s0.get('name', ''), 200)
            channel_id = channel_id_from_url(s0.get('url', ''))
        epoch = parse_iso_epoch(item.get('time', ''))
        row = {
            'videoId': vid,
            'watchedAt': epoch,
            'title': clean_field(title, 300),
            'channel': clean_field(channel, 200),
            'channelId': clean_field(channel_id, 40),
            'order': order,
        }
        order += 1
        prev = by_id.get(vid)
        if prev is None or row['watchedAt'] > prev['watchedAt']:
            by_id[vid] = row
    if not recognized:
        return None
    rows = list(by_id.values())
    rows.sort(key=lambda r: (-r['watchedAt'], r['order']))
    return rows[:MAX_HISTORY]


def parse_english_date(s):
    # Takeout's default HTML history uses e.g. "Nov 23, 2025, 1:38:42 AM GMT+03:30".
    m = re.search(r'([A-Z][a-z]{2}) (\d{1,2}), (\d{4}), (\d{1,2}):(\d{2}):(\d{2})\s*([AP]M)(?:\s*GMT([+-])(\d{1,2})(?::(\d{2}))?)?', s or '')
    if not m:
        return 0
    try:
        months = {'Jan': 1, 'Feb': 2, 'Mar': 3, 'Apr': 4, 'May': 5, 'Jun': 6, 'Jul': 7, 'Aug': 8, 'Sep': 9,
                  'Oct': 10, 'Nov': 11, 'Dec': 12}
        mon = months.get(m.group(1))
        if not mon:
            return 0
        day = int(m.group(2)); year = int(m.group(3))
        hour = int(m.group(4)) % 12
        if m.group(7).upper() == 'PM':
            hour += 12
        minute = int(m.group(5)); sec = int(m.group(6))
        off = 0
        if m.group(8) and m.group(9):
            off = int(m.group(9)) * 60 + (int(m.group(10)) if m.group(10) else 0)
            if m.group(8) == '-':
                off = -off
        dt = datetime.datetime(year, mon, day, hour, minute, sec, tzinfo=datetime.timezone.utc)
        return int(dt.timestamp() - off * 60)
    except Exception:
        return 0


def _history_row_from_block(block, order):
    try:
        low = block.lower()
        if 'google ads' in low or 'google 広告' in low or 'google anúncio' in low:
            return None
        # Title + video link anchor
        m = re.search(r'<a\b[^>]*href="([^"]*(?:watch\?v=|/shorts/)[^"]*)"[^>]*>(.*?)</a>', block, re.I | re.S)
        if not m:
            return None
        vid = video_id_from_url(html.unescape(m.group(1)))
        if not vid:
            return None
        title = clean_field(strip_tags(m.group(2)), 300)
        if title.startswith('http://') or title.startswith('https://'):
            title = ''
        channel = ''
        channel_id = ''
        for am in re.finditer(r'<a\b[^>]*href="([^"]+)"[^>]*>(.*?)</a>', block, re.I | re.S):
            href = html.unescape(am.group(1))
            if 'watch?v=' in href or '/shorts/' in href:
                continue
            cid = channel_id_from_url(href)
            txt = clean_field(strip_tags(am.group(2)), 200)
            if cid:
                channel_id = cid
                channel = txt
                break
            if ('youtube.com' in href or 'youtu.be' in href) and txt and not channel:
                channel = txt
        epoch = parse_english_date(strip_tags(block))
        return {'videoId': vid, 'watchedAt': epoch, 'title': title, 'channel': channel,
                'channelId': channel_id, 'order': order}
    except Exception:
        return None


def parse_history_html(text):
    if not isinstance(text, str):
        text = str(text)
    if len(text) > MAX_HTML:
        return []
    starts = [m.start() for m in re.finditer(r'<div[^>]*class="[^"]*outer-cell', text)]
    if starts:
        blocks = []
        for i, s in enumerate(starts[:20000]):
            e = starts[i + 1] if i + 1 < len(starts) else len(text)
            blocks.append(text[s:e])
    else:
        blocks = [text]
    by_id = {}
    order = 0
    for block in blocks:
        row = _history_row_from_block(block, order)
        if row is None:
            continue
        order += 1
        vid = row['videoId']
        prev = by_id.get(vid)
        if prev is None or row['watchedAt'] > prev['watchedAt']:
            by_id[vid] = row
    rows = list(by_id.values())
    rows.sort(key=lambda r: (-r['watchedAt'], r['order']))
    return rows[:MAX_HISTORY]


def parse_history_html_stream(chunks, stop_after=MAX_HISTORY):
    start_re = re.compile(r'<div[^>]*class="[^"]*outer-cell[^>]*>', re.I)
    by_id = {}
    order = 0
    started = False
    buf = ''
    for chunk in chunks:
        if not chunk:
            continue
        buf += chunk
        while True:
            if not started:
                m = start_re.search(buf)
                if not m:
                    if len(buf) > 1024:
                        buf = buf[-1024:]
                    break
                buf = buf[m.start():]
                started = True
            m2 = start_re.search(buf, 1)
            if not m2:
                break
            block = buf[:m2.start()]
            buf = buf[m2.start():]
            row = _history_row_from_block(block, order)
            if row is not None:
                order += 1
                vid = row['videoId']
                prev = by_id.get(vid)
                if prev is None or row['watchedAt'] > prev['watchedAt']:
                    by_id[vid] = row
            if len(by_id) >= stop_after:
                rows = list(by_id.values())
                rows.sort(key=lambda r: (-r['watchedAt'], r['order']))
                return rows[:MAX_HISTORY]
    if started and buf:
        row = _history_row_from_block(buf, order)
        if row is not None:
            vid = row['videoId']
            prev = by_id.get(vid)
            if prev is None or row['watchedAt'] > prev['watchedAt']:
                by_id[vid] = row
    rows = list(by_id.values())
    rows.sort(key=lambda r: (-r['watchedAt'], r['order']))
    return rows[:MAX_HISTORY]


def iter_zip_text(z, info, chunk_size=262144):
    dec = codecs.getincrementaldecoder('utf-8')('replace')
    first = True
    with z.open(info) as f:
        while True:
            raw = f.read(chunk_size)
            if not raw:
                break
            text = dec.decode(raw)
            if first:
                if text.startswith('\ufeff'):
                    text = text[1:]
                first = False
            if text:
                yield text
        tail = dec.decode(b'', True)
        if tail:
            yield tail


def parse_json_subs_generic(raw):
    # Support NewPipe/FreeTube-style subscription JSON exports as a bonus.
    if isinstance(raw, (bytes, bytearray)) and len(raw) > MAX_CSV:
        return []
    text = raw.decode('utf-8-sig', 'replace') if isinstance(raw, (bytes, bytearray)) else str(raw)
    if len(text) > MAX_CSV:
        return []
    try:
        data = json.loads(text)
    except Exception:
        return []
    out = []
    seen = set()

    def walk(o):
        if isinstance(o, dict):
            cid = ''
            for k in ('channelId', 'channel_id', 'id', 'url', 'channelUrl'):
                v = o.get(k)
                if isinstance(v, str):
                    c = channel_id_from_url(v)
                    if c:
                        cid = c
                        break
                    if k in ('channelId', 'channel_id', 'id') and valid_channel_id(v):
                        cid = v
                        break
            if cid and cid not in seen:
                title = ''
                for k in ('name', 'title', 'channelTitle', 'author'):
                    v = o.get(k)
                    if isinstance(v, str) and v.strip():
                        title = clean_field(v, 200)
                        break
                url = ''
                for k in ('url', 'channelUrl'):
                    v = o.get(k)
                    if isinstance(v, str) and 'http' in v and '/channel/' in v:
                        url = clean_field(v, 300)
                        break
                if not url:
                    url = 'https://www.youtube.com/channel/' + cid
                seen.add(cid)
                out.append((cid, title or cid, url))
                if len(out) >= MAX_SUBS:
                    return
            for v in o.values():
                walk(v)
        elif isinstance(o, list):
            for x in o:
                walk(x)
    walk(data)
    return out


def parse_archive(data, filename):
    subs = []
    hist = []
    has_subs = False
    has_hist = False
    seen_subs = set()
    lower = (filename or '').lower()
    is_zip = data[:4] == b'PK\x03\x04' or lower.endswith('.zip')
    notes = []

    def add_subs(rows):
        nonlocal has_subs
        for cid, title, url in rows:
            if cid and cid not in seen_subs:
                seen_subs.add(cid)
                subs.append((cid, clean_field(title, 200) or cid, clean_field(url, 300)))
                has_subs = True
                if len(subs) >= MAX_SUBS:
                    break

    def add_hist(rows):
        nonlocal has_hist
        if rows:
            hist.extend(rows)
            has_hist = True

    if is_zip:
        try:
            z = zipfile.ZipFile(io.BytesIO(data))
        except Exception as e:
            return [], [], False, False, 'Not a readable ZIP/Takeout archive (%s)' % e
        with z:
            infos = z.infolist()
            if len(infos) > MAX_ZIP_ENTRIES:
                return [], [], False, False, 'That ZIP has too many files to be a YouTube Takeout export.'

            def prio(info):
                low = info.filename.lower()
                return 0 if ('watch-history' in low or 'watch_history' in low or 'subscription' in low or 'history' in low) else 1

            infos = sorted(infos, key=prio)
            total_read = 0
            for info in infos:
                if info.is_dir() or info.file_size <= 0 or info.file_size > MAX_ENTRY:
                    continue
                name = info.filename.replace('\\', '/')
                base = name.rsplit('/', 1)[-1].lower()
                note = clean_field(name, 160)
                try:
                    if base.endswith('.csv'):
                        if info.file_size > MAX_CSV or total_read + info.file_size > MAX_TOTAL_READ:
                            continue
                        raw = z.read(info)
                        total_read += len(raw)
                        if len(raw) > MAX_CSV:
                            continue
                        rows = parse_subs_csv(raw)
                        if rows:
                            add_subs(rows)
                            if len(notes) < 12:
                                notes.append(note)
                    elif base.endswith('.json'):
                        if info.file_size > MAX_JSON or total_read + info.file_size > MAX_TOTAL_READ:
                            continue
                        raw = z.read(info)
                        total_read += len(raw)
                        if len(raw) > MAX_JSON:
                            continue
                        likely_history = (b'"titleUrl"' in raw[:200000] or b'"activityControls"' in raw[:200000]
                                          or 'watch-history' in base or 'history' in base or 'hist' in base)
                        rows = parse_history_json(raw) if likely_history else None
                        if rows:
                            add_hist(rows)
                            if len(notes) < 12:
                                notes.append(note)
                        else:
                            # only try generic subscription JSON on likely small metadata files
                            if len(raw) <= 4 * 1024 * 1024 and ('subscriptions' in base or 'subs' in base):
                                rows2 = parse_json_subs_generic(raw)
                                if rows2:
                                    add_subs(rows2)
                                    if len(notes) < 12:
                                        notes.append(note)
                    elif base.endswith('.html') or base.endswith('.htm'):
                        if total_read + info.file_size > MAX_TOTAL_READ:
                            continue
                        if info.file_size <= MAX_HTML:
                            raw = z.read(info)
                            total_read += len(raw)
                            if len(raw) > MAX_HTML:
                                continue
                            head = raw[:200000]
                            if b'watch?v=' in head or b'/shorts/' in head or b'outer-cell' in head:
                                text = raw.decode('utf-8-sig', 'replace')
                                rows = parse_history_html(text)
                                if rows:
                                    add_hist(rows)
                                    if len(notes) < 12:
                                        notes.append(note)
                        elif info.file_size <= MAX_HTML_STREAM and (
                                'watch' in base or ('history' in base and 'search' not in base)):
                            # Large Takeout watch-history.html (100+ MB): stream newest entries
                            # until the local history cap is reached instead of loading it all.
                            total_read += info.file_size
                            rows = parse_history_html_stream(iter_zip_text(z, info))
                            if rows:
                                add_hist(rows)
                                if len(notes) < 12:
                                    notes.append(note)
                except Exception:
                    continue
        if not has_subs and not has_hist:
            return [], [], False, False, 'No YouTube subscriptions.csv or watch-history file found in that ZIP.'
    else:
        if lower.endswith('.csv') or data[:200].lstrip().startswith(b'\xef\xbb\xbfChannel') or b'Channel Id' in data[:400] or b'Channel URL' in data[:400]:
            rows = parse_subs_csv(data)
            if rows:
                add_subs(rows)
        if not subs:
            rows = parse_history_json(data)
            if rows:
                add_hist(rows)
            elif not lower.endswith('.csv'):
                rows = parse_json_subs_generic(data)
                if rows:
                    add_subs(rows)
        if not hist and not subs and (lower.endswith(('.html', '.htm')) or b'outer-cell' in data[:200000]):
            text = data.decode('utf-8-sig', 'replace')
            rows = parse_history_html(text)
            if rows:
                add_hist(rows)
        # content sniff for ZIP without extension / HTML without extension
        if not subs and not hist and data[:2] == b'PK':
            return parse_archive(data, 'upload.zip')
        if not subs and not hist:
            return [], [], False, False, 'Unsupported file. Upload your Google Takeout .zip, subscriptions.csv, watch-history.json or watch-history.html.'

    # de-dupe/merge history across multiple files
    if has_hist:
        by_id = {}
        order = 0
        for row in hist:
            vid = row['videoId']
            if not valid_video_id(vid):
                continue
            r = dict(row)
            r['order'] = order
            order += 1
            prev = by_id.get(vid)
            if prev is None or r.get('watchedAt', 0) > prev.get('watchedAt', 0):
                by_id[vid] = r
        hist = list(by_id.values())
        hist.sort(key=lambda r: (-r.get('watchedAt', 0), r.get('order', 0)))
        hist = hist[:MAX_HISTORY]
    return subs, hist, has_subs, has_hist, (', '.join(notes) if notes else '')


def write_preview_files(state_dir, seq, subs, hist, has_subs, has_hist):
    subs_name = ''
    hist_name = ''
    if has_subs:
        subs_name = 'import_subs_%d.tsv' % seq
        tmp = os.path.join(state_dir, subs_name + '.tmp')
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            for cid, title, url in subs[:MAX_SUBS]:
                f.write('%s\t%s\t%s\n' % (cid, clean_field(title, 200), clean_field(url, 300)))
        os.replace(tmp, os.path.join(state_dir, subs_name))
    if has_hist:
        hist_name = 'import_hist_%d.tsv' % seq
        tmp = os.path.join(state_dir, hist_name + '.tmp')
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            for r in hist[:MAX_HISTORY]:
                f.write('%s\t%d\t%s\t%s\t%s\n' % (
                    r['videoId'], int(r.get('watchedAt', 0) or 0), clean_field(r.get('title', ''), 300),
                    clean_field(r.get('channel', ''), 200), clean_field(r.get('channelId', ''), 40)))
        os.replace(tmp, os.path.join(state_dir, hist_name))
    return subs_name, hist_name


# ---------------------------------------------------------------------------
# local upload server
# ---------------------------------------------------------------------------

def write_kv_atomic(path, kv):
    tmp = path + '.tmp'
    try:
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            for k, v in kv.items():
                v = clean_status_text(v, 500)
                f.write('%s=%s\n' % (k, v))
        os.replace(tmp, path)
    except Exception:
        pass


def read_kv(path):
    out = {}
    try:
        with open(path, 'r', encoding='utf-8') as f:
            for line in f:
                line = line.strip('\r\n')
                if not line or '=' not in line:
                    continue
                k, v = line.split('=', 1)
                out[k] = v
    except Exception:
        pass
    return out


def lan_ip():
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            s.connect(('8.8.8.8', 80))
            ip = s.getsockname()[0]
            if ip and not ip.startswith('127.'):
                return ip
        finally:
            s.close()
    except Exception:
        pass
    try:
        ip = socket.gethostbyname(socket.gethostname())
        if ip and not ip.startswith('127.'):
            return ip
    except Exception:
        pass
    return '127.0.0.1'


UPLOAD_PAGE = b'''<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>BananaTube Import</title><style>
body{font-family:sans-serif;background:#0f0f0f;color:#f1f1f1;margin:0;padding:24px;line-height:1.45}
.card{max-width:560px;margin:0 auto;background:#181818;border:1px solid #272727;border-radius:16px;padding:22px}
h1{font-size:24px;margin:0 0 10px;color:#ffd23f}
p{margin:10px 0;color:#cfcfcf}ol{color:#e8e8e8;padding-left:22px}li{margin:8px 0}
.box{background:#272727;border-radius:12px;padding:16px;margin:16px 0}
input[type=file]{width:100%;padding:12px;background:#0f0f0f;color:#f1f1f1;border:1px solid #444;border-radius:10px;margin:10px 0}
button{width:100%;padding:14px;border:0;border-radius:10px;background:#ffd23f;color:#0f0f0f;font-weight:700;font-size:17px}
a{color:#ffd23f}.small{font-size:13px;color:#9a9a9a}
</style></head><body><div class="card"><h1>BananaTube Import</h1>
<p>Upload your Google Takeout data here. It goes straight to your BananaTube device and is never uploaded to the internet.</p>
<ol><li>In <b>takeout.google.com</b>, choose <b>YouTube and YouTube Music</b>.</li>
<li>Click <b>All YouTube data included</b> (the button showing the number of types selected), click <b>Deselect all</b>, tick <b>History</b> and <b>Subscriptions</b>, then click <b>Next step</b>.</li>
<li>Under <b>Multiple formats</b>, set <b>History</b> to <b>JSON</b> (HTML also works). Click <b>Create export</b>, download the <b>.zip</b>, then choose it below.</li></ol>
<p class="small">Leave playlists, music, comments, videos and the other types unchecked to keep the archive small.</p>
<div class="box"><form method="post" action="/__ACTION__" enctype="multipart/form-data">
<input type="file" name="file" accept=".zip,.csv,.json,.html,.htm" required><button type="submit">Import on BananaTube</button></form></div>
<p class="small">You can also upload subscriptions.csv, watch-history.json or watch-history.html separately. Large archives are capped at 48 MB. If this page expires, reopen Import on BananaTube and reload this page.</p>
</div></body></html>'''


def result_page(ok, msg):
    color = '#ffd23f' if ok else '#f2655a'
    safe = html.escape(msg)
    status = 'Import complete' if ok else 'Import failed'
    page = ('<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">'
            '<title>BananaTube Import</title><style>body{font-family:sans-serif;background:#0f0f0f;color:#f1f1f1;margin:0;padding:24px}'
            '.card{max-width:560px;margin:0 auto;background:#181818;border:1px solid #272727;border-radius:16px;padding:22px}'
            'h1{font-size:24px;margin:0 0 10px;color:%s}p{color:#cfcfcf}button{width:100%%;padding:14px;border:0;border-radius:10px;'
            'background:#ffd23f;color:#0f0f0f;font-weight:700;font-size:17px}a{color:#ffd23f}</style></head><body><div class="card">'
            '<h1>%s</h1><p>%s</p><form method="get" action="/__BACK__"><button type="submit">Upload another file</button></form>'
            '<p class="small"><a href="/__BACK__">Back to BananaTube Import</a></p></div></body></html>') % (color, status, safe)
    return page.encode('utf-8')


class ImportState:
    def __init__(self, state_dir, status_path, token, ip, port):
        self.state_dir = state_dir
        self.status_path = status_path
        self.token = token
        self.ip = ip
        self.port = port
        self.base = {
            'state': 'ready',
            'url': 'http://%s:%d/' % (ip, port),
            'ip': ip,
            'port': str(port),
            'token': token,
            'seq': '0',
            'message': '',
            'subs': '0',
            'history': '0',
            'has_subs': '0',
            'has_history': '0',
            'preview_subs': '',
            'preview_history': '',
        }
        self.lock = threading.Lock()
        self.upload_lock = threading.Lock()
        self.seq = 0
        self.uploads = 0

    def update(self, **kw):
        with self.lock:
            self.base.update({k: str(v) for k, v in kw.items()})
            write_kv_atomic(self.status_path, self.base)

    def snapshot(self):
        with self.lock:
            return dict(self.base)

    def note_rejected(self, msg):
        with self.lock:
            self.seq += 1
            msg = clean_status_text(msg, 300)
            self.base.update({'state': 'error', 'seq': str(self.seq), 'message': msg,
                              'preview_subs': '', 'preview_history': ''})
            write_kv_atomic(self.status_path, self.base)
        return msg

    def process_upload(self, filename, data):
        with self.lock:
            self.seq += 1
            seq = self.seq
            self.uploads += 1
            if self.uploads > MAX_SESSION_UPLOADS:
                msg = clean_status_text('Upload limit reached for this Import screen session. Close it and open Import again to upload more files.', 300)
                self.base.update({'state': 'error', 'seq': str(seq), 'message': msg, 'preview_subs': '', 'preview_history': ''})
                write_kv_atomic(self.status_path, self.base)
                return False, msg, 0, 0
            msg = 'Parsing %s...' % clean_status_text(filename or 'upload', 120)
            self.base.update({'state': 'parsing', 'seq': str(seq), 'message': msg})
            write_kv_atomic(self.status_path, self.base)
        try:
            subs, hist, has_subs, has_hist, notes = parse_archive(data, filename or '')
            if not has_subs and not has_hist:
                msg = clean_status_text(notes or 'No YouTube subscriptions or watch history found in that file.', 300)
                self.update(state='error', message=msg, subs='0', history='0', has_subs='0', has_history='0', preview_subs='', preview_history='')
                return False, msg, 0, 0
            sn, hn = write_preview_files(self.state_dir, seq, subs, hist, has_subs, has_hist)
            parts = []
            if has_subs:
                parts.append('%d subscriptions' % len(subs))
            if has_hist:
                parts.append('%d history entries' % len(hist))
            msg = 'Imported ' + ' and '.join(parts)
            if notes:
                msg += ' (' + notes + ')'
            msg = clean_status_text(msg, 300)
            self.update(state='ok', message=msg, subs=str(len(subs) if has_subs else 0),
                        history=str(len(hist) if has_hist else 0), has_subs='1' if has_subs else '0',
                        has_history='1' if has_hist else '0', preview_subs=sn, preview_history=hn)
            return True, msg, len(subs) if has_subs else 0, len(hist) if has_hist else 0
        except Exception as e:
            msg = clean_status_text('Import error: %s' % e, 300)
            self.update(state='error', message=msg, subs='0', history='0', has_subs='0', has_history='0', preview_subs='', preview_history='')
            return False, msg, 0, 0


def parse_multipart(body, content_type):
    m = re.search(r'boundary=(?:"([^"]+)"|([^;]+))', content_type or '', re.I)
    if not m:
        return '', b''
    boundary = (m.group(1) or m.group(2)).strip()
    delim = b'--' + boundary.encode('latin1')
    parts = body.split(delim)
    for p in parts[1:]:
        if p.startswith(b'--'):
            break
        if p.startswith(b'\r\n'):
            p = p[2:]
        if p.startswith(b'\n'):
            p = p[1:]
        head, sep, data = p.partition(b'\r\n\r\n')
        if not sep:
            head, sep, data = p.partition(b'\n\n')
            if not sep:
                continue
        htext = head.decode('latin1', 'replace')
        if 'filename=' not in htext:
            continue
        fn = ''
        fm = re.search(r'filename="([^"]*)"', htext)
        if fm:
            fn = fm.group(1)
        if data.endswith(b'\r\n'):
            data = data[:-2]
        elif data.endswith(b'\n'):
            data = data[:-1]
        return fn, data
    return '', b''


def run_server(state_dir, status_path, parent_pid=0):
    token = secrets.token_hex(8)
    ip = lan_ip()
    holder = {}
    port_box = {'port': 0}

    def allowed_hosts():
        port = port_box.get('port', 0)
        return {('%s:%d' % (h, port)).lower() for h in (ip, '127.0.0.1', 'localhost')}

    def allowed_origins():
        port = port_box.get('port', 0)
        return {'http://%s:%d' % (h.lower(), port) for h in (ip, '127.0.0.1', 'localhost')}

    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = 'HTTP/1.1'
        server_version = 'BananaTubeImport'
        sys_version = ''
        timeout = 120

        def log_message(self, fmt, *args):
            pass

        def _host_ok(self):
            host = (self.headers.get('Host') or '').strip().lower()
            return host in allowed_hosts()

        def _origin_ok(self):
            origins = allowed_origins()
            origin = (self.headers.get('Origin') or '').strip().lower()
            # Referrer-Policy: no-referrer makes browsers send Origin: null (and no Referer)
            # for same-origin form posts. The unguessable token path + Host check still gate it.
            if origin and origin != 'null':
                return origin in origins
            ref = (self.headers.get('Referer') or '').strip().lower()
            if ref:
                return any(ref == o or ref.startswith(o + '/') for o in origins)
            return True

        def _discard_body(self, clen):
            if clen <= 0 or clen > MAX_DRAIN:
                return False
            remaining = clen
            try:
                while remaining > 0:
                    chunk = self.rfile.read(min(65536, remaining))
                    if not chunk:
                        break
                    remaining -= len(chunk)
            except Exception:
                return False
            return remaining == 0

        def _send(self, code, body, ctype='text/html; charset=utf-8', extra=None):
            self.send_response(code)
            self.send_header('Content-Type', ctype)
            self.send_header('Content-Length', str(len(body)))
            self.send_header('Cache-Control', 'no-store')
            self.send_header('X-Content-Type-Options', 'nosniff')
            self.send_header('X-Frame-Options', 'DENY')
            self.send_header('Referrer-Policy', 'no-referrer')
            self.send_header('Content-Security-Policy',
                             "default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'")
            self.send_header('Connection', 'close')
            self.close_connection = True
            if extra:
                for k, v in extra.items():
                    self.send_header(k, v)
            self.end_headers()
            try:
                self.wfile.write(body)
            except Exception:
                pass

        def _error_page(self, code, msg):
            page = result_page(False, msg).replace(b'__BACK__', ('%s/' % token).encode('ascii'))
            self._send(code, page)

        def do_GET(self):
            if not self._host_ok():
                self._send(403, b'Forbidden')
                return
            p = urllib.parse.urlparse(self.path).path
            st = holder.get('state')
            if not st:
                self._send(503, b'starting')
                return
            if p in ('', '/'):
                self._send(302, b'', 'text/plain', {'Location': '/%s/' % token})
                return
            if p == '/%s/' % token:
                page = UPLOAD_PAGE.replace(b'__ACTION__', ('%s/upload' % token).encode('ascii'))
                self._send(200, page)
                return
            self._send(404, b'Not found')

        def do_POST(self):
            try:
                clen = int(self.headers.get('Content-Length', '0'))
            except Exception:
                clen = -1
            if not self._host_ok() or not self._origin_ok():
                print('import server: rejected POST host=%r origin=%r referer=%r' % (
                    self.headers.get('Host'), self.headers.get('Origin'), self.headers.get('Referer')),
                    file=sys.stderr, flush=True)
                self._discard_body(clen)
                self._send(403, b'Forbidden')
                return
            p = urllib.parse.urlparse(self.path).path
            st = holder.get('state')
            if not st:
                self._discard_body(clen)
                self._send(503, b'starting')
                return
            if p != '/%s/upload' % token:
                self._discard_body(clen)
                if re.fullmatch(r'/[0-9a-fA-F]{16}/upload', p):
                    msg = 'This upload page expired. On BananaTube, close and reopen Import, then reload this page.'
                    st.note_rejected(msg)
                    print('import server: stale upload page POST', file=sys.stderr, flush=True)
                    self._error_page(409, msg)
                else:
                    self._send(404, b'Not found')
                return
            if clen < 0 or clen == 0:
                self._error_page(400, 'No file was chosen. Pick your Takeout ZIP or CSV/JSON/HTML file and try again.')
                return
            if clen > MAX_UPLOAD:
                msg = st.note_rejected('File is too large. Upload a Takeout ZIP with only History and Subscriptions (max 48 MB).')
                print('import server: rejected oversized POST clen=%d' % clen, file=sys.stderr, flush=True)
                self._discard_body(clen)
                self._error_page(413, msg)
                return
            if not st.upload_lock.acquire(blocking=False):
                self._discard_body(clen)
                self._error_page(429, 'Another upload is already being processed. Wait for it to finish and try again.')
                return
            try:
                body = bytearray()
                remaining = clen
                try:
                    while remaining > 0:
                        chunk = self.rfile.read(min(65536, remaining))
                        if not chunk:
                            break
                        body.extend(chunk)
                        remaining -= len(chunk)
                except Exception as e:
                    self._error_page(400, 'Upload interrupted: %s' % clean_status_text(e, 120))
                    return
                if remaining > 0:
                    self._error_page(400, 'Upload interrupted before the file finished.')
                    return
                try:
                    filename, filedata = parse_multipart(bytes(body), self.headers.get('Content-Type', ''))
                except Exception:
                    filename, filedata = '', b''
                if not filedata:
                    self._error_page(400, 'No file was chosen. Pick your Takeout ZIP or CSV/JSON/HTML file and try again.')
                    return
                ok, msg, _nsubs, _nhist = st.process_upload(filename, filedata)
                print('import server: upload result ok=%s bytes=%d' % ('1' if ok else '0', clen), file=sys.stderr, flush=True)
                page = result_page(ok, msg).replace(b'__BACK__', ('%s/' % token).encode('ascii'))
                self._send(200 if ok else 400, page)
            finally:
                st.upload_lock.release()

    class LimitedThreadingHTTPServer(http.server.ThreadingHTTPServer):
        daemon_threads = True
        allow_reuse_address = True
        request_queue_size = 16

        def __init__(self, server_address, handler):
            self._slots = threading.BoundedSemaphore(8)
            super().__init__(server_address, handler)

        def process_request(self, request, client_address):
            if not self._slots.acquire(blocking=False):
                try:
                    request.sendall(b'HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
                except Exception:
                    pass
                self.shutdown_request(request)
                return
            try:
                super().process_request(request, client_address)
            except Exception:
                self._slots.release()
                raise

        def process_request_thread(self, request, client_address):
            try:
                super().process_request_thread(request, client_address)
            finally:
                self._slots.release()

    ready = False
    httpd = None
    for port in list(range(8765, 8796)) + [0]:
        try:
            httpd = LimitedThreadingHTTPServer(('0.0.0.0', port), Handler)
            ready = True
            break
        except Exception:
            continue
    if not ready or not httpd:
        write_kv_atomic(status_path, {'state': 'error', 'message': 'Could not open a local upload port', 'url': ''})
        return 1
    port = httpd.server_address[1]
    port_box['port'] = port
    st = ImportState(state_dir, status_path, token, ip, port)
    holder['state'] = st
    st.update()
    # exit if the app dies so no server is left behind
    if parent_pid:
        def watchdog():
            while True:
                time.sleep(1)
                try:
                    if os.getppid() != parent_pid or not os.path.exists('/proc/%d' % parent_pid):
                        os._exit(0)
                except Exception:
                    os._exit(0)
        threading.Thread(target=watchdog, daemon=True).start()
    try:
        httpd.serve_forever(poll_interval=0.5)
    except KeyboardInterrupt:
        pass
    finally:
        try:
            httpd.server_close()
        except Exception:
            pass
    return 0


# ---------------------------------------------------------------------------
# For You recommendations (anonymous, local ranking)
# ---------------------------------------------------------------------------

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


def get_text(url, timeout=8):
    if not https_url_ok(url):
        return ''
    ctx = ssl_context()
    req = urllib.request.Request(url, headers={'User-Agent': UA_BROWSER, 'Accept-Language': 'en-US,en;q=0.9',
                                               'Accept-Encoding': 'gzip',
                                               'Accept': 'application/atom+xml,application/xml;q=0.9,*/*;q=0.5'})
    opener = urllib.request.build_opener(urllib.request.HTTPSHandler(context=ctx), HttpsOnlyRedirectHandler())
    with opener.open(req, timeout=timeout) as r:
        raw = r.read(1024 * 1024 + 1)
        enc = r.headers.get('Content-Encoding', '')
    raw = decode_http_body(raw, enc, 1024 * 1024)
    return raw.decode('utf-8', 'replace')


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
    try:
        data = post_json('https://www.youtube.com/youtubei/v1/next?prettyPrint=false',
                         {'context': ctx, 'videoId': seed}, timeout=6)
    except Exception:
        return []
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


def fetch_rss(channel_id):
    if not valid_channel_id(channel_id):
        return []
    url = 'https://www.youtube.com/feeds/videos.xml?channel_id=' + urllib.parse.quote(channel_id)
    text = ''
    for attempt in range(2):
        try:
            text = get_text(url, timeout=5)
            if text:
                break
        except Exception:
            text = ''
        if attempt == 0:
            time.sleep(0.25)
    if not text:
        return []
    try:
        root = ET.fromstring(text)
    except Exception:
        return []
    ns = {'a': 'http://www.w3.org/2005/Atom', 'yt': 'http://www.youtube.com/xml/schemas/2015',
          'media': 'http://search.yahoo.com/mrss/'}
    feed_title = ''
    t = root.find('a:title', ns)
    if t is not None and t.text:
        feed_title = t.text.strip()
    out = []
    for e in root.findall('a:entry', ns):
        vid = e.findtext('yt:videoId', default='', namespaces=ns).strip()
        if not valid_video_id(vid):
            continue
        title = (e.findtext('a:title', default='', namespaces=ns) or '').strip()
        if not title:
            continue
        published = (e.findtext('a:published', default='', namespaces=ns) or '').strip()
        epoch = parse_iso_epoch(published)
        author = (e.findtext('a:author/a:name', default='', namespaces=ns) or feed_title or '').strip()
        views = ''
        grp = e.find('media:group', ns)
        if grp is not None:
            stats = grp.find('media:statistics', ns)
            if stats is not None and stats.get('views'):
                views = fmt_count(stats.get('views')) + ' views'
        out.append({
            'videoId': vid, 'title': clean_field(title, 300), 'channel': clean_field(author, 200),
            'channelId': channel_id, 'duration': '', 'views': clean_field(views, 60),
            'published': fmt_relative(epoch), 'epoch': epoch,
        })
    return out


def read_tsv_lines(path):
    out = []
    try:
        with open(path, 'r', encoding='utf-8') as f:
            for line in f:
                line = line.strip('\r\n')
                if not line or line.startswith('#'):
                    continue
                out.append(line.split('\t'))
    except Exception:
        pass
    return out


def load_profile_inputs(state_dir):
    subs = []
    for p in read_tsv_lines(os.path.join(state_dir, 'imported_subs.tsv')):
        if len(p) >= 3 and valid_channel_id(p[0]):
            subs.append({'channelId': p[0], 'title': p[1], 'url': p[2]})
    hist = []
    for p in read_tsv_lines(os.path.join(state_dir, 'imported_history.tsv')):
        if len(p) >= 5 and valid_video_id(p[0]):
            try:
                ts = int(p[1])
            except Exception:
                ts = 0
            hist.append({'videoId': p[0], 'watchedAt': ts, 'title': p[2], 'channel': p[3], 'channelId': p[4]})
    local = []
    for p in read_tsv_lines(os.path.join(state_dir, 'history.tsv')):
        if p and valid_video_id(p[0]):
            local.append({'videoId': p[0], 'title': p[2] if len(p) > 2 else '',
                          'channel': p[3] if len(p) > 3 else ''})
    return subs, hist, local


def subscription_feed_weights(subs, hist, local):
    by_id = {}
    by_title = {}
    for i, h in enumerate(hist[:160]):
        cid = h.get('channelId') or ''
        if valid_channel_id(cid):
            by_id[cid] = by_id.get(cid, 0.0) + max(1.0, 12.0 - i * 0.08)
    for i, h in enumerate(local[:60]):
        ch = (h.get('channel') or '').strip().lower()
        cid = h.get('channelId') or ''
        if valid_channel_id(cid):
            by_id[cid] = by_id.get(cid, 0.0) + max(1.0, 12.0 - i * 0.3)
        elif ch:
            by_title[ch] = by_title.get(ch, 0.0) + max(1.0, 13.0 - i * 0.3)
    for s in subs:
        t = (s.get('title') or '').strip().lower()
        if t and t in by_title:
            by_id[s['channelId']] = by_id.get(s['channelId'], 0.0) + min(16.0, by_title[t])
    return by_id


def build_subscription_feed(state_dir, subs, hist, local, rss_cache=None):
    now = int(time.time())
    out_path = os.path.join(state_dir, 'subscription_feed.tsv')
    tmp = out_path + '.tmp'
    if not subs:
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write('# built=%d subs=0 channels=0 items=0\n' % now)
        os.replace(tmp, out_path)
        return {'items': 0, 'channels': 0}
    weights = subscription_feed_weights(subs, hist, local)
    ranked = sorted(subs, key=lambda s: (-weights.get(s['channelId'], 0.0),
                                         (s.get('title') or '').lower(), s['channelId']))
    selected = []
    seen_ch = set()
    for s in ranked:
        cid = s['channelId']
        if cid in seen_ch:
            continue
        seen_ch.add(cid)
        selected.append(s)
        if len(selected) >= 180:
            break
    cache = dict(rss_cache or {})
    missing = [s for s in selected if s['channelId'] not in cache]
    if missing:
        def safe_rss(channel_id):
            try:
                return fetch_rss(channel_id)
            except Exception:
                return []
        with concurrent.futures.ThreadPoolExecutor(max_workers=16) as ex:
            futs = {ex.submit(safe_rss, s['channelId']): s['channelId'] for s in missing}
            for fut in concurrent.futures.as_completed(futs):
                cid = futs[fut]
                try:
                    cache[cid] = fut.result()
                except Exception:
                    cache[cid] = []
    watched = set()
    for h in local:
        if valid_video_id(h.get('videoId')):
            watched.add(h['videoId'])
    for h in hist:
        if valid_video_id(h.get('videoId')):
            watched.add(h['videoId'])
    cand = []
    seen_v = set()
    for s in selected:
        cid = s['channelId']
        entries = cache.get(cid) or []
        entries = [e for e in entries if isinstance(e, dict) and valid_video_id(e.get('videoId'))]
        entries.sort(key=lambda x: -(x.get('epoch', 0) or 0))
        aff = min(15.0, weights.get(cid, 0.0) * 0.55)
        for j, e in enumerate(entries):
            vid = e['videoId']
            if vid in watched or vid in seen_v:
                continue
            seen_v.add(vid)
            ep = e.get('epoch', 0) or 0
            age_days = max(0.0, (now - ep) / 86400.0) if ep else 30.0
            freshness = max(0.0, 12.0 - age_days * 0.8)
            rank_bonus = 3.0 if j == 0 else (1.5 if j == 1 else (0.6 if j == 2 else 0.0))
            score = aff + freshness + rank_bonus + max(0.0, (min(len(entries), 10) - j) * 0.04)
            item = dict(e)
            item['channelId'] = cid
            item['channel'] = clean_field(s.get('title') or e.get('channel', ''), 200)
            item['published'] = fmt_relative(ep) if ep else clean_field(e.get('published', ''), 80)
            cand.append((score, ep, item))
    cand.sort(key=lambda x: (-x[0], -x[1], x[2]['videoId']))
    picked = []
    picked_ids = set()
    per_ch = {}
    for score, ep, item in cand:
        if len(picked) >= 60:
            break
        cid = item['channelId']
        if per_ch.get(cid, 0) >= 3 or item['videoId'] in picked_ids:
            continue
        picked_ids.add(item['videoId'])
        per_ch[cid] = per_ch.get(cid, 0) + 1
        picked.append(item)
    if len(picked) < 60:
        for score, ep, item in cand:
            if len(picked) >= 60:
                break
            if item['videoId'] in picked_ids:
                continue
            picked_ids.add(item['videoId'])
            picked.append(item)
    with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
        f.write('# built=%d subs=%d channels=%d items=%d\n' % (now, len(subs), len(selected), len(picked)))
        for c in picked:
            f.write('%s\t%s\t%s\t%s\t%s\t%s\t%s\n' % (
                c['videoId'], clean_field(c.get('title', ''), 300), clean_field(c.get('channel', ''), 200),
                clean_field(c.get('channelId', ''), 40), '', clean_field(c.get('views', ''), 60),
                clean_field(c.get('published', ''), 80)))
    os.replace(tmp, out_path)
    return {'items': len(picked), 'channels': len(selected)}


def build_recommendations(state_dir):
    subs, hist, local = load_profile_inputs(state_dir)
    if not subs and not hist:
        try:
            build_subscription_feed(state_dir, subs, hist, local, {})
        except Exception:
            pass
        return {'subs': len(subs), 'history': len(hist), 'items': 0}
    # Newest watched seeds: local device history first, then imported history.
    watched = set()
    seeds = []
    for h in local:
        watched.add(h['videoId'])
        if valid_video_id(h['videoId']) and h['videoId'] not in seeds:
            seeds.append(h['videoId'])
    for h in hist:
        watched.add(h['videoId'])
        if valid_video_id(h['videoId']) and h['videoId'] not in seeds and len(seeds) < 14:
            seeds.append(h['videoId'])
    seeds = seeds[:4]

    hist_channel_weight = {}
    for i, h in enumerate(hist[:120]):
        cid = h.get('channelId') or ''
        if valid_channel_id(cid):
            hist_channel_weight[cid] = hist_channel_weight.get(cid, 0.0) + max(1.0, 10.0 - i * 0.05)
    for h in local[:20]:
        cid = h.get('channelId') or ''
        if valid_channel_id(cid):
            hist_channel_weight[cid] = hist_channel_weight.get(cid, 0.0) + 3.0

    # Pick channels to pull RSS uploads from: history-overlapping subscriptions first, then import order.
    ordered = []
    seen_ch = set()
    if subs:
        ranked = sorted(subs, key=lambda s: (-hist_channel_weight.get(s['channelId'], 0.0)))
        for s in ranked:
            cid = s['channelId']
            if cid not in seen_ch:
                seen_ch.add(cid)
                ordered.append(s)
            if len(ordered) >= 10:
                break

    cand = {}

    def add_candidate(item, score, source):
        vid = item['videoId']
        if not valid_video_id(vid) or vid in watched:
            return
        cur = cand.get(vid)
        if cur is None:
            cur = dict(item)
            cur['score'] = 0.0
            cur['sources'] = set()
            cand[vid] = cur
        cur['score'] += score
        cur['sources'].add(source)
        for k in ('title', 'channel', 'channelId', 'duration', 'views', 'published'):
            if not cur.get(k) and item.get(k):
                cur[k] = item[k]

    # Fetch Watch-Next related lists and subscription RSS feeds in one concurrent batch so total
    # refresh time is the slowest request instead of two sequential thread-pool rounds.
    rel_lists = []
    rss_lists = []
    rss_cache = {}
    if seeds or ordered:
        def safe_result(fut):
            try:
                return fut.result()
            except Exception:
                return []

        with concurrent.futures.ThreadPoolExecutor(max_workers=10) as ex:
            rel_futs = [ex.submit(fetch_related, seed) for seed in seeds]
            rss_futs = [ex.submit(fetch_rss, s['channelId']) for s in ordered]
            rel_lists = [safe_result(f) for f in rel_futs]
            rss_lists = [safe_result(f) for f in rss_futs]
        for si, entries in enumerate(rss_lists):
            if si < len(ordered):
                rss_cache[ordered[si]['channelId']] = entries

    # 1) Watch-next related videos seeded by recent watch history.
    for si, rel in enumerate(rel_lists):
        w = 10.0 - si * 1.1
        for rank, item in enumerate(rel[:14]):
            bonus = max(0.0, (8 - rank) * 0.35)
            ch_bonus = 1.5 if item.get('channelId') and item['channelId'] in hist_channel_weight else 0.0
            add_candidate(item, w + bonus + ch_bonus, 'related')

    # 2) Latest uploads from subscribed channels via public RSS.
    for si, entries in enumerate(rss_lists):
        if not entries:
            continue
        entries.sort(key=lambda x: -(x.get('epoch', 0) or 0))
        for j, item in enumerate(entries[:4]):
            base = 17.0 if j == 0 else (10.0 if j == 1 else (5.0 if j == 2 else 3.0))
            recency = 0.0
            ep = item.get('epoch') or 0
            if ep:
                age_days = max(0.0, (time.time() - ep) / 86400.0)
                recency = max(0.0, 4.0 - min(4.0, age_days / 7.0))
            add_candidate(item, base + recency, 'subscription')

    # If almost everything was filtered because it was already watched, reuse older RSS entries already fetched.
    if len(cand) < 4:
        for entries in rss_lists:
            for item in entries[4:10]:
                vid = item['videoId']
                if not valid_video_id(vid):
                    continue
                cur = cand.get(vid)
                if cur is None:
                    cur = dict(item)
                    cur['score'] = 1.0
                    cur['sources'] = {'subscription'}
                    cand[vid] = cur

    items = list(cand.values())
    items.sort(key=lambda c: (-c['score'], -(c.get('epoch', 0) or 0), c['videoId']))
    items = items[:60]
    out_path = os.path.join(state_dir, 'recommended.tsv')
    tmp = out_path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
        f.write('# built=%d subs=%d history=%d related_seeds=%d channels=%d\n' % (
            int(time.time()), len(subs), len(hist), len(seeds), len(ordered)))
        for c in items:
            f.write('%s\t%s\t%s\t%s\t%s\t%s\t%s\n' % (
                c['videoId'], clean_field(c.get('title', ''), 300), clean_field(c.get('channel', ''), 200),
                clean_field(c.get('channelId', ''), 40), clean_field(c.get('duration', ''), 20),
                clean_field(c.get('views', ''), 60), clean_field(c.get('published', ''), 80)))
    os.replace(tmp, out_path)
    sub_res = {'items': 0, 'channels': 0}
    try:
        sub_res = build_subscription_feed(state_dir, subs, hist, local, rss_cache)
    except Exception as e:
        print('subscription feed build failed: %s' % e, file=sys.stderr)
    return {'subs': len(subs), 'history': len(hist), 'related_seeds': len(seeds), 'channels': len(ordered),
            'items': len(items), 'subfeed_items': sub_res.get('items', 0), 'subfeed_channels': sub_res.get('channels', 0)}


# ---------------------------------------------------------------------------
# Kids home feed lives in the standalone kids_feed.py helper (minimal imports for fast startup).
# The `kids` command mode delegates there so existing scripts keep working.
# ---------------------------------------------------------------------------


# ---------------------------------------------------------------------------
# command line
# ---------------------------------------------------------------------------

def main():
    args = sys.argv[1:]
    if not args:
        print('usage: import_tool.py server <stateDir> <statusFile> [parentPid] | recommend <stateDir> | kids <stateDir> <request.json> <out.tsv> | parse <file> <outDir>', file=sys.stderr)
        return 2
    mode = args[0]
    if mode == 'server' and len(args) >= 3:
        parent = int(args[3]) if len(args) > 3 and args[3].isdigit() else 0
        return run_server(args[1], args[2], parent)
    if mode == 'recommend' and len(args) >= 2:
        state_dir = args[1]
        try:
            res = build_recommendations(state_dir)
            print(json.dumps(res))
            return 0
        except Exception as e:
            print('recommend failed: %s' % e, file=sys.stderr)
            return 1
    if mode == 'kids' and len(args) >= 4:
        try:
            sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
            import kids_feed
            res = kids_feed.build_kids_feed(args[1], args[2], args[3])
            print(json.dumps(res))
            return 0
        except Exception as e:
            print('kids feed failed: %s' % e, file=sys.stderr)
            return 1
    if mode == 'parse' and len(args) >= 3:
        try:
            with open(args[1], 'rb') as f:
                data = f.read(MAX_UPLOAD + 1)
            if len(data) > MAX_UPLOAD:
                print(json.dumps({'error': 'file too large'}))
                return 1
            subs, hist, has_subs, has_hist, notes = parse_archive(data, os.path.basename(args[1]))
            os.makedirs(args[2], exist_ok=True)
            sn, hn = write_preview_files(args[2], 1, subs, hist, has_subs, has_hist)
            print(json.dumps({'subs': len(subs) if has_subs else 0, 'history': len(hist) if has_hist else 0,
                              'has_subs': has_subs, 'has_history': has_hist, 'notes': notes,
                              'preview_subs': sn, 'preview_history': hn}))
            return 0
        except Exception as e:
            print(json.dumps({'error': str(e)}))
            return 1
    print('usage error', file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main())
