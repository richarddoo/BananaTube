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
import math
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
from collections import Counter, defaultdict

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
_NON_ALNUM_RE = re.compile(r'[^a-z0-9]+')
_CTRL_TRANS = str.maketrans({**{i: ' ' for i in range(32)}, 127: ' '})
_APOS_TRANS = str.maketrans({'\u2019': None, "'": None})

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
    s = str(s).translate(_CTRL_TRANS).strip()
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
                         {'context': ctx, 'videoId': seed}, timeout=3.5)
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


def _renderer_text(v):
    if not isinstance(v, dict):
        return ''
    if isinstance(v.get('simpleText'), str):
        return v['simpleText']
    if isinstance(v.get('content'), str):
        return v['content']
    if isinstance(v.get('runs'), list):
        return ''.join(str(r.get('text', '')) for r in v['runs'] if isinstance(r, dict))
    return ''


def _parse_video_renderer(vr):
    if not isinstance(vr, dict):
        return None
    vid = vr.get('videoId')
    if not valid_video_id(vid):
        return None
    title = _renderer_text(vr.get('title'))
    if not title:
        return None
    owner = vr.get('ownerText') or vr.get('longBylineText') or vr.get('shortBylineText')
    channel = _renderer_text(owner)
    cid = find_channel_id(owner)
    if not cid:
        cid = find_channel_id(vr.get('navigationEndpoint'))
    views = _renderer_text(vr.get('shortViewCountText')) or _renderer_text(vr.get('viewCountText'))
    return {
        'videoId': vid,
        'title': clean_field(title, 300),
        'channel': clean_field(channel, 200),
        'channelId': cid if valid_channel_id(cid) else '',
        'duration': clean_field(_renderer_text(vr.get('lengthText')), 20),
        'views': clean_field(views, 60),
        'published': clean_field(_renderer_text(vr.get('publishedTimeText')), 80),
    }


def fetch_search(query, params='EgIIBA==', limit=18):
    q = clean_field(query, 100).strip()
    if not q:
        return []
    ctx = {'client': {'clientName': 'WEB', 'clientVersion': CLIENT_VERSION, 'hl': 'en', 'gl': 'US'}}
    body = {'context': ctx, 'query': q}
    if params:
        body['params'] = params
    try:
        data = post_json('https://www.youtube.com/youtubei/v1/search?prettyPrint=false', body, timeout=4)
    except Exception:
        return []
    out = []
    seen = set()
    try:
        for kind in ('videoRenderer', 'lockupViewModel'):
            for node in walk_key(data, kind):
                item = _parse_video_renderer(node) if kind == 'videoRenderer' else parse_lockup(node)
                if not item:
                    continue
                vid = item.get('videoId', '')
                if not valid_video_id(vid) or vid in seen:
                    continue
                seen.add(vid)
                out.append(item)
                if len(out) >= limit:
                    return out
            if len(out) >= limit:
                break
    except Exception:
        pass
    return out


def fmt_duration_seconds(seconds):
    try:
        sec = int(seconds)
    except Exception:
        return ''
    if sec <= 0:
        return ''
    if sec >= 3600:
        return '%d:%02d:%02d' % (sec // 3600, (sec % 3600) // 60, sec % 60)
    return '%d:%02d' % (sec // 60, sec % 60)


_PLAYER_META_BLOCKED = threading.Event()


def fetch_video_oembed(video_id):
    if not valid_video_id(video_id):
        return {}
    watch_url = 'https://www.youtube.com/shorts/' + video_id
    url = 'https://www.youtube.com/oembed?url=' + urllib.parse.quote(watch_url, safe='') + '&format=json'
    try:
        text = get_text(url, timeout=2.5)
        data = json.loads(text) if text else None
    except Exception:
        return {}
    if not isinstance(data, dict):
        return {}
    try:
        w = int(data.get('width') or 0)
        h = int(data.get('height') or 0)
    except Exception:
        return {}
    if w <= 0 or h <= 0:
        return {}
    return {'is_short': h > w}


def _fetch_video_player_meta(video_id):
    if _PLAYER_META_BLOCKED.is_set():
        return {}
    ctx = {'client': {'clientName': 'WEB', 'clientVersion': CLIENT_VERSION, 'hl': 'en', 'gl': 'US'}}
    try:
        data = post_json('https://www.youtube.com/youtubei/v1/player?prettyPrint=false',
                         {'context': ctx, 'videoId': video_id}, timeout=2.5)
    except Exception:
        return {}
    if not isinstance(data, dict):
        return {}
    ps = data.get('playabilityStatus')
    if isinstance(ps, dict) and ps.get('status') == 'LOGIN_REQUIRED':
        _PLAYER_META_BLOCKED.set()
        return {}
    out = {}
    vd = data.get('videoDetails')
    if isinstance(vd, dict):
        dur = fmt_duration_seconds(vd.get('lengthSeconds'))
        if dur:
            out['duration'] = dur
    mf = data.get('microformat')
    pm = mf.get('playerMicroformatRenderer') if isinstance(mf, dict) else None
    if isinstance(pm, dict):
        canonical = pm.get('canonicalUrl')
        if not isinstance(canonical, str) or not canonical:
            canonical = pm.get('urlCanonical')
        if isinstance(canonical, str) and canonical:
            out['is_short'] = '/shorts/' in canonical.lower()
        elif isinstance(pm.get('isShortsEligible'), bool):
            out['is_short'] = bool(pm.get('isShortsEligible'))
    return out


def fetch_video_meta(video_id):
    if not valid_video_id(video_id):
        return {}
    out = fetch_video_oembed(video_id)
    player = _fetch_video_player_meta(video_id)
    if player:
        out.update(player)
    return out


def fetch_video_duration(video_id):
    return _fetch_video_player_meta(video_id).get('duration', '')


def title_marks_short(title):
    return bool(re.search(r'#shorts?(?![a-z0-9])', str(title or '').lower()))


def fetch_video_meta_many(video_ids, workers=32):
    ids = []
    seen = set()
    for vid in video_ids or []:
        if valid_video_id(vid) and vid not in seen:
            seen.add(vid)
            ids.append(vid)
    if not ids:
        return {}

    def safe(vid):
        try:
            return vid, fetch_video_meta(vid)
        except Exception:
            return vid, {}

    out = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(workers, len(ids))) as ex:
        futs = [ex.submit(safe, vid) for vid in ids]
        for fut in concurrent.futures.as_completed(futs):
            vid, meta = fut.result()
            if isinstance(meta, dict) and meta:
                out[vid] = meta
    return out


def fill_missing_durations(items, workers=16):
    need = [it for it in items if isinstance(it, dict) and valid_video_id(it.get('videoId'))
            and not clean_field(it.get('duration') or '', 20)]
    if not need:
        return 0
    added = 0

    def safe(vid):
        try:
            return fetch_video_duration(vid)
        except Exception:
            return ''

    with concurrent.futures.ThreadPoolExecutor(max_workers=min(workers, len(need))) as ex:
        futs = {ex.submit(safe, it['videoId']): it for it in need}
        for fut in concurrent.futures.as_completed(futs):
            it = futs[fut]
            try:
                dur = fut.result()
            except Exception:
                dur = ''
            if dur:
                it['duration'] = dur
                added += 1
    return added


def fetch_rss(channel_id):
    if not valid_channel_id(channel_id):
        return []
    url = 'https://www.youtube.com/feeds/videos.xml?channel_id=' + urllib.parse.quote(channel_id)
    text = ''
    for attempt in range(2):
        try:
            text = get_text(url, timeout=3.5)
            if text:
                break
        except Exception:
            text = ''
        if attempt == 0:
            time.sleep(0.2)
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


# ---------------------------------------------------------------------------
# Personal topic taxonomy + local interest model
# ---------------------------------------------------------------------------

_TOPIC_SPECS = [
    ('music', 'Music', """
        music, song, songs, singer, singing, album, albums, lyrics, lyrical, remix, remixes, mashup,
        concert, concerts, live performance, official audio, music video, mv, karaoke, guitar, guitars,
        pianist, piano, violin, saxophone, drummer, drums, orchestra, symphony, opera, jazz, blues,
        rock music, metal music, pop music, hip hop, rap, rapper, freestyle rap, edm, dj, electronic music,
        soundtrack, ost, melody, acoustic, vocals, vocal, band, bands, musician, producer, beatmaker,
        vevo, taylor swift, drake, kanye, kendrick, rihanna, beyonce, adele, ed sheeran, bruno mars,
        billie eilish, the weeknd, ariana grande, justin bieber, post malone, dua lipa, coldplay,
        imagine dragons, linkin park, queen, the beatles, bts, blackpink, stray kids, twice, newjeans,
        aespa, seventeen, nct, txt, enhypen, le sserafim, kpop, k pop, jpop, j pop
    """),
    ('gaming', 'Gaming', """
        game, games, gaming, gamer, gamers, gameplay, playthrough, walkthrough, lets play, speedrun,
        speedruns, speedrunning, minecraft, roblox, fortnite, gta, grand theft auto, valorant,
        league of legends, dota, counter strike, csgo, cs2, call of duty, warzone, overwatch,
        apex legends, pubg, free fire, among us, elden ring, dark souls, bloodborne, zelda, mario,
        pokemon, terraria, stardew valley, baldur s gate, cyberpunk, the witcher, god of war,
        resident evil, modded, mod, mods, shader, shaders, bedrock, java edition, no commentary,
        boss fight, npc, dlc, esports, e sports, twitch, steam, nintendo, playstation, ps5, ps4,
        xbox, xbox series, game pass, switch, pc gaming, gaming pc, fps, rpg, mmo, mmorpg,
        battle royale, survival game, indie game, game review, game dev, game development, unity,
        unreal engine, roguelike, metroidvania, moba, fighting game, pokemon go, hypixel, hermitcraft,
        dream smp, creeper, redstone, ender dragon, nether, hardcore survival, 100 days
    """),
    ('movies_tv', 'Movies & TV', """
        movie, movies, film, films, cinema, trailer, trailers, teaser, official trailer, movie clip,
        film clip, movie scene, best scene, tv show, tv series, web series, season finale,
        series finale, full episode, box office, oscar, oscars, academy awards, emmy, golden globe,
        actor, actress, director, filmmaker, screenwriter, hollywood, bollywood, netflix, hulu,
        disney plus, hbo, hbo max, prime video, apple tv, paramount plus, peacock, marvel, mcu,
        dc comics, dcu, star wars, harry potter, lord of the rings, hobbit, jurassic park,
        fast and furious, mission impossible, john wick, stranger things, breaking bad,
        game of thrones, house of the dragon, the last of us, squid game, wednesday, doctor who
    """),
    ('anime', 'Anime & Animation', """
        anime, anime opening, anime ending, manga, manhwa, manhua, otaku, waifu, shonen, shounen,
        isekai, slice of life, animation, animated, animated short, cartoon, cartoons, animator,
        anime edit, amv, jujutsu kaisen, demon slayer, kimetsu no yaiba, one piece, naruto,
        naruto shippuden, boruto, attack on titan, shingeki no kyojin, dragon ball, dragon ball z,
        dragon ball super, my hero academia, boku no hero, fullmetal alchemist, hunter x hunter,
        death note, tokyo ghoul, chainsaw man, spy x family, solo leveling, dandadan, frieren,
        re zero, sword art online, studio ghibli, ghibli, pixar, dreamworks, disney animation,
        adventure time, spongebob, rick and morty, avatar the last airbender, bluey, paw patrol
    """),
    ('comedy', 'Comedy', """
        comedy, funny, funniest, comedy sketch, sketch comedy, sketch, sketches, stand up, standup,
        comedian, comedians, prank, pranks, prankster, meme, memes, parody, parodies, joke, jokes,
        skit, skits, roast, bloopers, bloopers and outtakes, fails, funny moments,
        try not to laugh, snl, saturday night live, improv, comic, comedy special, funny video,
        comedy video, vine, vines, epic fails
    """),
    ('sports', 'Sports', """
        football, soccer, basketball, nba, nfl, ncaa, cricket, ipl, tennis, golf, baseball, mlb,
        hockey, nhl, formula 1, formula one, f1, motogp, nascar, racing, race highlights,
        motorsport, ufc, mma, boxing, wrestlemania, wwe, wrestling, match highlights,
        game highlights, goals, touchdown, slam dunk, three pointer, free kick, penalty,
        world cup, premier league, la liga, serie a, bundesliga, champions league, europa league,
        super bowl, playoffs, super bowl, olympics, olympic, athletics, sprint, marathon, cycling,
        tour de france, skateboarding, surfing, snowboarding, skiing, sports, sports highlights
    """),
    ('news', 'News & Politics', """
        news, breaking news, news update, news today, politics, political, election, elections,
        president, prime minister, governor, senator, congress, parliament, white house, kremlin,
        policy, geopolitics, foreign policy, military, war, ukraine, russia ukraine, israel, gaza,
        trump, biden, harris, obama, putin, zelensky, netanyahu, nato, united nations, protest,
        protests, riot, vote, voting, campaign, inauguration, supreme court, legislation,
        senate, world news, local news, fox news, cnn, bbc news, sky news, msnbc, nbc news,
        abc news, reuters, ap news, daily news, news analysis, news report
    """),
    ('tech', 'Technology', """
        tech, technology, tech review, gadget, gadgets, unboxing, unbox, smartphone, smartphones,
        iphone, ipad, android, samsung galaxy, google pixel, smartwatch, apple watch, laptop,
        laptops, macbook, computer, pc, pc build, pc building, gaming pc, gpu, graphics card, cpu,
        motherboard, nvidia, amd, intel, qualcomm, snapdragon, apple, samsung, windows, windows 11,
        macos, linux, ubuntu, ios, virtual reality, vr, augmented reality, ar, meta quest, oculus,
        quest 3, headphones, earbuds, airpods, speaker, soundbar, camera, dslr, mirrorless, drone,
        dji, gopro, router, monitor, keyboard, mouse, ssd, ram, charger, power bank, smart home,
        alexa, siri, mkbhd, marques brownlee, linus tech tips, unbox therapy, jerryrigeverything
    """),
    ('programming', 'Programming & AI', """
        programming, coding, code, coder, developer, software developer, software engineer,
        software engineering, computer science, python, javascript, typescript, java, rust, golang,
        go programming, cpp, c plus plus, c sharp, dotnet, html, css, react, reactjs, nodejs,
        node js, vue, angular, nextjs, tailwind, sql, database, algorithm, algorithms,
        data structures, leetcode, competitive programming, devops, docker, kubernetes, git, github,
        api, backend, frontend, full stack, web development, app development, android development,
        ios development, machine learning, deep learning, artificial intelligence, ai, ai tools,
        chatgpt, gpt, openai, claude, anthropic, gemini, llm, llms, neural network, neural networks,
        stable diffusion, midjourney, prompt engineering, data science, data scientist, tensorflow,
        pytorch, open source, haskell, lua, ruby on rails, php, swift, kotlin, vim, neovim, vs code,
        terminal, a i
    """),
    ('science', 'Science', """
        science, scientific, physics, chemistry, biology, astronomy, astrophysics, cosmology,
        quantum, quantum physics, relativity, thermodynamics, electromagnetism, optics, genetics,
        dna, rna, evolution, neuroscience, brain, anatomy, microbiology, bacteria, virus, viruses,
        vaccine, space, outer space, universe, cosmos, galaxy, galaxies, planet, planets,
        solar system, nasa, spacex, esa, telescope, james webb, hubble, mars, moon, jupiter, saturn,
        venus, mercury planet, black hole, black holes, neutron star, supernova, big bang,
        dark matter, dark energy, exoplanet, asteroid, comet, rocket, rocket launch, mars rover,
        curiosity rover, perseverance, international space station, iss, satellite, earth science,
        geology, volcano, earthquake, climate change, environment, ecology, experiment, experiments,
        scientist, scientists, research, breakthrough, kurzgesagt, veritasium, vsauce, scishow,
        pbs space time, minutephysics, physics girl, mark rober, alien life, aliens, astrobiology
    """),
    ('learning', 'Learning', """
        learn, learning, education, educational, tutorial, tutorials, lesson, lessons, lecture,
        lectures, course, courses, class, classes, teacher, professor, student, students, school,
        college, university, study, studying, exam, exams, homework, math, maths, mathematics,
        algebra, calculus, geometry, trigonometry, statistics, probability, equation, equations,
        language learning, learn english, english lesson, english grammar, grammar, vocabulary,
        pronunciation, spanish lesson, french lesson, japanese lesson, korean lesson, chinese lesson,
        duolingo, babbel, philosophy, philosopher, psychology, sociology, anthropology, explained,
        crash course, ted ed, ted talk, khan academy, 3blue1brown, numberphile, study tips,
        note taking, essay, essay writing, geography, map, maps, flags, country facts,
        general knowledge, quiz, trivia, science max
    """),
    ('history', 'History', """
        history, historical, historian, ancient, ancient history, medieval, middle ages, roman,
        romans, roman empire, greek, greece, ancient greece, egypt, egyptian, ancient egypt,
        pharaoh, pyramid, pyramids, world war, world war 1, world war 2, ww1, ww2, wwi, wwii,
        cold war, civil war, revolution, dynasties, dynasty, knight, knights, samurai, viking,
        vikings, aztec, maya, inca, archaeology, archaeologist, artifact, artifacts, ruins,
        century, 18th century, 19th century, 20th century, civilization, civilizations, ottoman,
        byzantine, persian empire, mongol, napoleon, hitler, stalin, churchill, lincoln, kennedy,
        colonial, independence, ancient rome, medieval history, history documentary, oversimplified
    """),
    ('food', 'Food & Cooking', """
        food, foods, cooking, cook, cooks, cooked, recipe, recipes, baking, bake, baked, baker,
        bakery, chef, kitchen, meal, meals, dinner, lunch, breakfast, brunch, dessert, desserts,
        cake, cakes, cupcake, cupcakes, bread, sourdough, pasta, pizza, burger, burgers, sandwich,
        tacos, taco, sushi, ramen, noodle, noodles, fried rice, bbq, barbecue, grill, grilling,
        steak, chicken, beef, pork, seafood, shrimp, vegan, vegetarian, plant based, salad, soup,
        stew, curry, chocolate, cookie, cookies, donut, donuts, pancake, pancakes, coffee, espresso,
        latte, tea, smoothie, juice, snack, snacks, mukbang, street food, food review, food tour,
        taste test, cooking show, masterchef, gordon ramsay, joshua weissman, binging with babish,
        babish, tasty, food science
    """),
    ('travel', 'Travel', """
        travel, traveling, travelling, traveler, traveller, trip, trips, road trip, vacation,
        vacationing, holiday, holidays, destination, destinations, itinerary, hotel, hotels,
        resort, flight, flights, airport, airline, backpacking, backpacker, tour, tours, tourism,
        tourist, sightseeing, city guide, travel guide, travel vlog, travel video, beach, beaches,
        island, islands, cruise, road trip, weekend getaway, abroad, passport, visa, nomad,
        digital nomad, kara and nate, mark wiens, ryan trahan, wanderlust
    """),
    ('fitness', 'Fitness & Health', """
        fitness, workout, workouts, work out, exercise, exercises, exercising, gym, gym workout,
        training, weight training, strength training, muscle, muscles, bodybuilding, bodybuilder,
        weight loss, lose weight, fat loss, belly fat, abs, six pack, diet, diets, nutrition,
        healthy, health, healthy eating, wellness, self care, yoga, pilates, stretching, stretch,
        mobility, cardio, running, runner, marathon, half marathon, 5k, 10k, swimming, swim,
        martial arts, karate, taekwondo, bjj, jiu jitsu, crossfit, calisthenics, home workout,
        no equipment, physio, physical therapy, injury, doctor, medical, medicine, hospital,
        surgery, mental health, anxiety, depression, adhd, autism, sleep, insomnia, breathing,
        meditation, mindfulness, longevity, biohacking, supplement, supplements, protein, calories,
        keto, intermittent fasting, vegan diet, huberman, dr berg, athlean x
    """),
    ('fashion', 'Fashion & Beauty', """
        fashion, outfit, outfits, clothing, clothes, dress, dresses, shoes, sneakers, streetwear,
        makeup, make up, beauty, cosmetics, cosmetic, skincare, skin care, hair, hairstyle,
        hairstyles, haircut, hairdresser, barber, perfume, fragrance, cologne, runway, supermodel,
        grwm, get ready with me, thrift, thrifting, thrift flip, luxury fashion, gucci, prada,
        louis vuitton, chanel, dior, zara, shein, vogue, vanity fair, nail art, nails, lashes,
        eyebrows, lipstick, foundation, concealer, sunscreen, anti aging, glow up, lookbook, ootd,
        capsule wardrobe, styling, stylist, makeup tutorial, skincare routine
    """),
    ('autos', 'Autos', """
        car, cars, automobile, automotive, vehicle, vehicles, truck, trucks, suv, sedan,
        sports car, supercar, supercars, hypercar, electric car, electric vehicle, ev, tesla,
        model s, model 3, model x, model y, cybertruck, bmw, mercedes, mercedes benz, audi,
        porsche, ferrari, lamborghini, mclaren, bugatti, koenigsegg, mustang, corvette, camaro,
        dodge, hellcat, ford, chevrolet, chevy, toyota, honda, nissan, gt r, gtr, subaru, mazda,
        lexus, volkswagen, vw, hyundai, kia, volvo, jaguar, land rover, jeep, engine, engines,
        horsepower, dyno, drift, drifting, car review, car build, car restoration, restoration,
        barn find, motorcycle, motorbike, supermoto, dirt bike, scooter, semi truck, rv, motorhome,
        car meet, car show, car detailing, car detailing, tuning, tuned, modded car, jdm,
        formula drift, ken block, donut media, doug demuro
    """),
    ('diy', 'DIY & Home', """
        diy, do it yourself, how to build, woodworking, woodwork, carpentry, carpenter, wood,
        workshop, renovation, renovating, remodel, remodeling, home improvement, home renovation,
        interior design, interior decorating, decor, home decor, decoration, decorations, furniture,
        furniture makeover, upcycle, upcycling, refurbish, refurbishment, furniture restoration,
        cleaning, clean with me, cleaning motivation, organization, organizing, declutter,
        decluttering, minimalist, minimalism, home organization, home hacks, life hacks, plumbing,
        electrical, wiring, drywall, painting walls, home gym, garage, backyard, patio, deck,
        decking, fence, roofing, concrete, cement, masonry, welding, metalworking, blacksmithing,
        blacksmith, craft, crafts, crafting, handmade, sewing, knitting, crochet, embroidery,
        3d printing, 3d printer, laser cutting, cnc, epoxy, resin art, wood turning, power tools
    """),
    ('art', 'Art & Design', """
        art, arts, artist, artists, artwork, drawing, drawings, draw, drawn, sketch, sketches,
        sketching, painting, paintings, painter, paint, watercolor, watercolour, acrylic painting,
        oil painting, digital art, digital painting, illustration, illustrator, graphic design,
        graphic designer, typography, logo design, calligraphy, hand lettering, sculpture, sculptor,
        ceramics, pottery, clay, origami, paper craft, papercraft, photography, photographer,
        photo shoot, photoshoot, photo editing, photoshop, adobe photoshop, adobe illustrator,
        adobe premiere, after effects, blender 3d, blender tutorial, 3d modeling, 3d art, animate,
        procreate, ipad art, speedpaint, speed painting, art challenge, art tutorial, bob ross,
        museum, gallery, contemporary art, fine art, street art, graffiti, tattoo, tattoo artist,
        tattoo design, comic, comics, comic book, character design, pixel art, concept art
    """),
    ('nature', 'Nature & Outdoors', """
        nature, wildlife, wild animals, outdoors, outdoor, hiking, hike, hiker, camping, camper,
        campsite, tent, fishing, fisher, angler, fly fishing, hunting, hunter, deer hunting,
        birdwatching, bird watching, birding, birds, bird, forest, forest walk, woods, mountain,
        mountains, mountain biking, ocean, sea, river, lake, waterfall, waterfalls, national park,
        national parks, national geographic, safari, savanna, jungle, rainforest, desert, canyon,
        glacier, arctic, antarctica, garden, gardening, gardener, plants, plant, houseplant,
        houseplants, plant care, flowers, flower, bonsai, aquarium, terrarium, foraging, mushrooms,
        wilderness survival, bushcraft, bbc earth, nature documentary, wildlife documentary,
        wild life, storm chasing, aurora, northern lights
    """),
    ('pets', 'Pets & Animals', """
        pet, pets, dog, dogs, puppy, puppies, doggy, doggo, cat, cats, kitten, kittens, kitty,
        bunny, rabbit, rabbits, hamster, guinea pig, parrot, parrots, cockatiel, fish tank,
        pet fish, reptile, reptiles, snake, snakes, lizard, gecko, turtle, tortoise, horse, horses,
        pony, pet care, dog training, puppy training, cat behavior, funny pets, animal, animals,
        animal facts, cute animals, vet, veterinarian, veterinary, pet adoption, shelter dog,
        rescue dog, service dog, k9, dog breed, cat breed, pet food, raw feeding, pet vlog,
        cat videos, dog videos
    """),
    ('podcasts', 'Podcasts', """
        podcast, podcasts, podcast episode, full podcast, podcast clip, joe rogan,
        joe rogan experience, lex fridman, huberman lab, diary of a ceo, call her daddy,
        impact theory, tim ferriss, all in podcast, pivot podcast, acquired, starters,
        my first million, flagrant, bad friends, tigerbelly, h3 podcast, impaulsive, the yard,
        basement yard, distractible, h3h3, talk show, interview, interviews, conversation,
        long form conversation, debate, roundtable
    """),
    ('truecrime', 'True Crime & Mystery', """
        true crime, unsolved mystery, unsolved mysteries, serial killer, serial killers, murder,
        murders, murder mystery, cold case, cold cases, homicide, detective, forensic, forensics,
        criminal psychology, jcs, mrballen, bailey sarian, explore with us, true crime documentary,
        crime documentary, creepypasta, missing person, vanished, investigation discovery
    """),
    ('books', 'Books & Writing', """
        book, books, novel, novels, author, authors, writer, writers, writing, writing tips,
        writing advice, screenwriting, storytelling, storyteller, poetry, poem, poems, poet,
        literature, literary, book review, book reviews, booktube, booktok, reading, read aloud,
        audiobook, audiobooks, library, bookstore, book haul, tbr, kindle, goodreads, fiction,
        nonfiction, non fiction, fantasy books, sci fi books, science fiction books, romance books,
        comics, fanfiction, journaling, journal, essay, essays, nanowrimo, stephen king,
        brandon sanderson, j k rowling, tolkien, george rr martin, writing prompt
    """),
    ('finance', 'Business & Finance', """
        business, finance, financial, money, investing, investment, investor, invest, stocks,
        stock, stock market, shares, shareholder, dividend, dividends, portfolio, etf, index fund,
        mutual fund, retirement, 401k, roth ira, real estate, rental property, passive income,
        side hustle, entrepreneur, entrepreneurship, startup, startups, founder, ceo, company,
        companies, corporation, marketing, ecommerce, e commerce, dropshipping, dropshipper, sales,
        negotiation, career, job, jobs, salary, resume, interview tips, freelancing, freelance,
        coaching, consulting, economy, economics, economic, inflation, recession, gdp,
        federal reserve, interest rates, cryptocurrency, crypto, bitcoin, ethereum, blockchain,
        nft, web3, trading, trader, day trading, forex, wealth, rich people, get rich, millionaire,
        billionaire, debt, credit card, loan, mortgage, banking, bank, tax, taxes, budget,
        budgeting, saving money, financial freedom, money habits, dave ramsey, graham stephan,
        minority mindset, ali abdaal, alex hormozi, hormozi, grant cardone, gary vee
    """),
    ('lifestyle', 'Lifestyle & Vlogs', """
        vlog, vlogs, daily vlog, day in the life, morning routine, night routine, weekly vlog,
        week in my life, lifestyle, storytime, story time, haul, shopping haul, house tour,
        apartment tour, room tour, desk setup, setup tour, productivity, productive day,
        self improvement, life advice, adulting, college life, q and a, q a, wedding, relationship,
        dating, couple, couples, family vlog, daily life, aesthetic, life update, weekend vlog,
        vlogmas, travel day, moving vlog, new apartment, day in my life
    """),
]
_TOPIC_NAMES = {tid: name for tid, name, _ in _TOPIC_SPECS}
_TOPIC_ORDER = [tid for tid, _, _ in _TOPIC_SPECS]
_TOPIC_INDEX = {tid: i for i, tid in enumerate(_TOPIC_ORDER)}
_TOPIC_MATCH = None
_CLASSIFY_CACHE = {}
_NORM_CACHE = {}

# Signed-out Home feeds are recency-first: only fresh uploads enter the pool, ideally from the
# last week, with a hard cutoff so stale watch-next filler cannot creep back in.
HOME_IDEAL_AGE_DAYS = 7.0
HOME_FRESH_AGE_DAYS = 14.0
HOME_MAX_AGE_DAYS = 30.0
HOME_RECENCY_BONUS = 12.0
HOME_RECENCY_TAU_DAYS = 14.0
# For You ordering: watched/subscribed channels first (latest uploads, then older/missed uploads),
# then similar-content picks from other channels at the bottom of the feed.
FOR_YOU_LATEST_FRAC = 0.60
FOR_YOU_DISCOVERY_FRAC = 0.20
SEARCH_RECENT_PARAMS = 'EgIIBA=='
RSS_CACHE_FILE = 'rss_cache.json'
RSS_CACHE_TTL_SEC = 3 * 3600
RSS_CACHE_FAIL_TTL_SEC = 15 * 60
RSS_ALWAYS_REFRESH = 16
RSS_HISTORY_ALWAYS_REFRESH = 4
RSS_FORCE_MIN_AGE_SEC = 60
RSS_CACHE_MAX_ITEMS = 20
LINK_CACHE_FILE = 'related_cache.json'
LINK_CACHE_TTL_SEC = 30 * 60
LINK_CACHE_FAIL_TTL_SEC = 2 * 60
LINK_CACHE_MAX_ITEMS = 24
BLOCKED_FILE = 'blocked_channels.tsv'
BLOCKED_TOPICS_FILE = 'blocked_topics.tsv'
META_CACHE_FILE = 'video_meta_cache.json'
META_CACHE_TTL_SEC = 30 * 86400
META_CACHE_MAX_ITEMS = 4000
HOME_FEED_FORMAT = 2  # v2: Home feeds exclude Shorts (long-press player canonicalUrl check)

_PAUSE_WORDS = set("""
a an the and or but if then else for of to in on at by with from as is are was were be been being
this that these those it its you your yours we our ours they their he she his her i me my mine
not no yes do does did doing have has had having will would can could should shall may might must
about into over under again once here there when where why how what which who whom whose all any
both each few more most other some such only own same so than too very just also vs versus feat
ft featuring official video videos audio full episode part live new best top worst ever first last
long short shorts clip clips highlight highlights reaction reactions review reviews series season
trailer teaser hd 4k 1080p 720p 2020 2021 2022 2023 2024 2025 2026 2027 day days week weeks month
months year years today tonight morning evening night watch watching watched
""".split())


def _norm_text(s):
    if not s:
        return ''
    s = _NON_ALNUM_RE.sub(' ', str(s).lower().translate(_APOS_TRANS)).strip()
    return (' ' + s + ' ') if s else ''


def _norm_tokens(s):
    if not s:
        return ()
    key = s if isinstance(s, str) else str(s)
    cached = _NORM_CACHE.get(key)
    if cached is not None:
        return cached
    toks = tuple(_NON_ALNUM_RE.sub(' ', key.lower().translate(_APOS_TRANS)).split())
    if len(_NORM_CACHE) < 12000:
        _NORM_CACHE[key] = toks
    return toks


def _norm_keyword(s):
    s = str(s).lower().replace('\u2019', "'").replace("'", '')
    return re.sub(r'[^a-z0-9]+', ' ', s).strip()


def _topic_matchers():
    global _TOPIC_MATCH
    if _TOPIC_MATCH is not None:
        return _TOPIC_MATCH
    tids = []
    by_first = {}
    for tid, _name, raw in _TOPIC_SPECS:
        ti = len(tids)
        tids.append(tid)
        seen = set()
        kws = []
        for term in raw.replace('\n', ',').split(','):
            k = _norm_keyword(term)
            if k and k not in seen:
                seen.add(k)
                kws.append(k)
        for k in kws:
            ktoks = tuple(k.split())
            if ktoks:
                by_first.setdefault(ktoks[0], []).append((len(k), len(ktoks), k, ktoks, ti))
    for lst in by_first.values():
        lst.sort(key=lambda x: -x[0])
    _TOPIC_MATCH = (tids, by_first)
    return _TOPIC_MATCH


def _classify_tokens(toks):
    if not toks:
        return {}
    tids, by_first = _topic_matchers()
    n = len(toks)
    nt = len(tids)
    next_ok = [0] * nt
    uniq = [None] * nt
    for i in range(n):
        cands = by_first.get(toks[i])
        if not cands:
            continue
        for _clen, L, k, ktoks, ti in cands:
            if i < next_ok[ti] or i + L > n:
                continue
            if toks[i:i + L] != ktoks:
                continue
            u = uniq[ti]
            if u is None:
                uniq[ti] = {k}
            else:
                u.add(k)
            next_ok[ti] = i + L
    hits = {}
    for ti, u in enumerate(uniq):
        if u:
            hits[tids[ti]] = min(4.0, sum(1.0 + min(0.8, len(m) / 12.0) for m in u))
    return hits


def classify_title(title):
    if not title:
        return {}
    cached = _CLASSIFY_CACHE.get(title)
    if cached is not None:
        return cached
    hits = _classify_tokens(_norm_tokens(title))
    if len(_CLASSIFY_CACHE) < 20000:
        _CLASSIFY_CACHE[title] = hits
    return hits


def _title_tokens(title):
    out = set()
    for tok in _norm_tokens(title):
        if len(tok) < 3 or tok.isdigit() or tok in _PAUSE_WORDS:
            continue
        out.add(tok)
    return out


def _parse_view_count(s):
    if not s:
        return 0
    t = str(s).lower().replace(',', '')
    m = re.search(r'(\d+(?:\.\d+)?)\s*([kmb])?', t)
    if not m:
        return 0
    try:
        v = float(m.group(1))
    except Exception:
        return 0
    u = m.group(2) or ''
    if u == 'k':
        v *= 1e3
    elif u == 'm':
        v *= 1e6
    elif u == 'b':
        v *= 1e9
    return int(v)


def _parse_published_age_days(s):
    if not s:
        return None
    t = str(s).lower()
    t = t.strip()
    if t in ('today', 'just now', 'now'):
        return 0.1
    if t == 'yesterday':
        return 1.0
    # Compact YouTube labels: "2d ago", "2w ago", "2mo ago", "1y ago", "11h ago", "30m ago".
    m = re.search(r'(\d+)\s*(mo|yr|wk|hr|min|sec|[smhdwy])\s+ago', t)
    if m:
        n = int(m.group(1))
        unit = m.group(2)
        mult = {'s': 1.0 / 86400.0, 'sec': 1.0 / 86400.0, 'm': 1.0 / 1440.0, 'min': 1.0 / 1440.0,
                'h': 1.0 / 24.0, 'hr': 1.0 / 24.0, 'd': 1.0, 'w': 7.0, 'wk': 7.0,
                'mo': 30.0, 'y': 365.0, 'yr': 365.0}[unit]
        return n * mult
    m = re.search(r'(\d+)\s*(second|minute|hour|day|week|month|year)s?\s+ago', t)
    if not m:
        return None
    n = int(m.group(1))
    unit = m.group(2)
    mult = {'second': 1.0 / 86400.0, 'minute': 1.0 / 1440.0, 'hour': 1.0 / 24.0,
            'day': 1.0, 'week': 7.0, 'month': 30.0, 'year': 365.0}[unit]
    return n * mult


def _canon_channel(s):
    return ' '.join(_norm_tokens(s))


def _strip_channel_suffix(t):
    if not t:
        return t
    skip = {'official', 'tv', 'channel', 'music', 'vevo', 'shorts', 'clips', 'live', 'hd', '4k', 'topic'}
    words = [w for w in t.split() if w not in skip]
    return ' '.join(words) if words else t


def _resolve_channel_id(model, channel_id, channel_title):
    if valid_channel_id(channel_id or ''):
        return channel_id
    c = _canon_channel(channel_title)
    if not c:
        return ''
    m = model['name_map']
    cid = m.get(c)
    if cid:
        return cid
    return m.get(_strip_channel_suffix(c), '')


def _build_profile_model(subs, hist, local, library, now):
    sub_map = {}
    ordered_subs = []
    for s in subs:
        cid = s.get('channelId') or ''
        if not valid_channel_id(cid) or cid in sub_map:
            continue
        item = dict(s)
        item['title'] = clean_field(item.get('title') or cid, 200)
        sub_map[cid] = item
        ordered_subs.append(item)

    raw_hist = []
    for h in hist:
        vid = h.get('videoId') or ''
        if valid_video_id(vid):
            item = dict(h)
            item['watchedAt'] = int(h.get('watchedAt') or 0)
            raw_hist.append(item)
    raw_hist.sort(key=lambda x: -x['watchedAt'])
    hist_sorted = []
    by_id = {}
    for h in raw_hist:
        cur = by_id.get(h['videoId'])
        if cur is None:
            cur = h
            by_id[h['videoId']] = cur
            hist_sorted.append(cur)
        else:
            for k in ('title', 'channel', 'channelId'):
                if not cur.get(k) and h.get(k):
                    cur[k] = h[k]

    chan_titles = {}

    def note_chan(cid, title):
        if not valid_channel_id(cid or ''):
            return
        title = clean_field(title or '', 200)
        if title and cid not in chan_titles:
            chan_titles[cid] = title

    for s in ordered_subs:
        note_chan(s['channelId'], s.get('title'))
    for h in hist_sorted:
        note_chan(h.get('channelId'), h.get('channel'))

    name_map = {}

    def add_name(name, cid):
        c = _canon_channel(name)
        if not c or not valid_channel_id(cid or ''):
            return
        name_map.setdefault(c, cid)
        st = _strip_channel_suffix(c)
        if st:
            name_map.setdefault(st, cid)

    for cid, title in chan_titles.items():
        add_name(title, cid)
    for s in ordered_subs:
        add_name(s.get('title', ''), s['channelId'])

    ch_raw = defaultdict(float)
    ch_cat_raw = defaultdict(lambda: defaultdict(float))
    watches = []
    watched_ids = set()

    def add_watch(vid, title, channel, cid_hint, weight, local_flag, source, order):
        cid = _resolve_channel_id({'name_map': name_map}, cid_hint, channel)
        title = clean_field(title or '', 300)
        channel = clean_field(channel or '', 200)
        if not channel and cid:
            channel = chan_titles.get(cid, '')
        if cid and channel:
            if cid not in chan_titles:
                chan_titles[cid] = channel
            add_name(channel, cid)
        cats = classify_title(title)
        w = {
            'videoId': vid, 'title': title, 'channel': channel, 'channelId': cid,
            'weight': float(weight), 'local': bool(local_flag), 'source': source,
            'order': order, 'title_cats': cats,
        }
        watches.append(w)
        if cid:
            ch_raw[cid] += float(weight)
            if cats:
                for tid, val in cats.items():
                    ch_cat_raw[cid][tid] += float(weight) * min(2.0, 0.6 + 0.25 * val)
        return w

    for idx, h in enumerate(hist_sorted):
        ts = int(h.get('watchedAt') or 0)
        if ts > now + 2 * 86400:
            ts = now
        if ts > 0:
            age = max(0.0, (now - ts) / 86400.0)
            weight = max(0.02, 0.5 ** (age / 45.0))
        else:
            weight = max(0.02, 0.6 * (0.985 ** min(idx, 400)))
        vid = h['videoId']
        watched_ids.add(vid)
        add_watch(vid, h.get('title', ''), h.get('channel', ''), h.get('channelId', ''),
                  weight, False, 'import', idx)

    local_seen = set()
    for idx, h in enumerate(local[:80]):
        vid = h.get('videoId') or ''
        if not valid_video_id(vid) or vid in local_seen:
            continue
        local_seen.add(vid)
        weight = max(0.35, 2.4 * (0.85 ** idx))
        watched_ids.add(vid)
        add_watch(vid, h.get('title', ''), h.get('channel', ''), '', weight, True, 'local', idx)

    lib_seen = set()
    for idx, item in enumerate(library[:200]):
        vid = item.get('videoId') or ''
        if not valid_video_id(vid) or vid in lib_seen:
            continue
        lib_seen.add(vid)
        kind = item.get('kind') or 'saved'
        base = 1.9 if kind == 'liked' else 0.9
        weight = base * max(0.35, 1.0 - idx / 400.0)
        watched_ids.add(vid)
        add_watch(vid, item.get('title', ''), item.get('channel', ''), '',
                  weight, True, 'library:' + kind, idx)

    for cid, title in list(chan_titles.items()):
        cats = classify_title(title)
        if cats and (cid in sub_map or ch_raw.get(cid, 0) > 0):
            for tid, val in cats.items():
                ch_cat_raw[cid][tid] += 1.1 * min(2.0, 0.6 + 0.25 * val)

    for cid in sub_map:
        ch_raw[cid] += 0.55

    max_raw = max(ch_raw.values(), default=0.0)
    aff_norm = {}
    if max_raw > 0:
        denom = math.log1p(max_raw)
        for cid, raw in ch_raw.items():
            if raw > 0 and denom > 0:
                aff_norm[cid] = math.log1p(raw) / denom

    tok_raw = defaultdict(float)
    for w in watches:
        toks = _title_tokens(w['title'])
        if not toks:
            continue
        share = w['weight'] / max(1.0, len(toks) ** 0.5)
        for t in toks:
            tok_raw[t] += share
    max_tok = max(tok_raw.values(), default=0.0)
    token_norm = {}
    if max_tok > 0:
        for t, v in tok_raw.items():
            if v >= max_tok * 0.025:
                token_norm[t] = v / max_tok

    return {
        'sub_map': sub_map, 'subs': ordered_subs, 'hist': hist_sorted, 'local': local,
        'library': library, 'chan_titles': chan_titles, 'name_map': name_map,
        'watches': watches, 'watched_ids': watched_ids, 'ch_raw': dict(ch_raw),
        'ch_cat_raw': ch_cat_raw, 'aff_norm': aff_norm, 'token_norm': token_norm,
        'channel_cat_prob': {}, 'now': now,
    }


def _finalize_channel_categories(model, rss_cache, now):
    chan_titles = model['chan_titles']
    name_map = model['name_map']
    for cid, entries in (rss_cache or {}).items():
        if not valid_channel_id(cid):
            continue
        if not entries:
            continue
        if cid not in chan_titles:
            for e in entries:
                if isinstance(e, dict) and e.get('channel'):
                    t = clean_field(e['channel'], 200)
                    if t:
                        chan_titles[cid] = t
                        name_map.setdefault(_canon_channel(t), cid)
                        st = _strip_channel_suffix(_canon_channel(t))
                        if st:
                            name_map.setdefault(st, cid)
                        break
        if cid not in chan_titles:
            continue
        if cid in model['ch_cat_raw'] and model['ch_cat_raw'][cid]:
            pass
        # Add channel-title signal for channels not yet classified from watched content.
        title_cats = classify_title(chan_titles.get(cid, ''))
        if title_cats and cid not in model['sub_map'] and model['ch_raw'].get(cid, 0.0) <= 0:
            for tid, val in title_cats.items():
                model['ch_cat_raw'][cid][tid] += 0.9 * min(2.0, 0.6 + 0.25 * val)
        entries = [e for e in entries if isinstance(e, dict) and valid_video_id(e.get('videoId'))]
        entries.sort(key=lambda e: -(int(e.get('epoch') or 0)))
        for j, e in enumerate(entries[:15]):
            cats = classify_title(e.get('title', ''))
            if not cats:
                continue
            w = max(0.5, 1.0 - j * 0.035)
            for tid, val in cats.items():
                model['ch_cat_raw'][cid][tid] += w * min(2.0, 0.55 + 0.25 * val)
    probs = {}
    for cid, cats in model['ch_cat_raw'].items():
        total = sum(cats.values())
        if total <= 0:
            continue
        probs[cid] = {tid: v / total for tid, v in cats.items() if v / total >= 0.03}
    model['channel_cat_prob'] = probs


def _compute_topic_scores(model):
    scores = defaultdict(float)
    evidence = defaultdict(float)
    for w in model['watches']:
        cats = w['title_cats']
        if not cats:
            continue
        total = sum(cats.values())
        if total <= 0:
            continue
        for tid, val in cats.items():
            share = val / total
            strength = min(1.8, 0.65 + 0.3 * val)
            scores[tid] += w['weight'] * share * strength
            evidence[tid] += share
    for s in model['subs']:
        cid = s['channelId']
        prob = model['channel_cat_prob'].get(cid) or {}
        if not prob:
            continue
        aff = model['aff_norm'].get(cid, 0.0)
        base = 1.3 + 2.3 * aff
        for tid, p in prob.items():
            if p < 0.08:
                continue
            scores[tid] += base * p
            evidence[tid] += min(1.0, p * 1.5)
    return scores, evidence


def _pick_topics(scores, evidence, limit=9):
    if not scores:
        return []
    ranked = sorted(scores.items(), key=lambda kv: (-kv[1], _TOPIC_INDEX.get(kv[0], 99)))
    top = ranked[0][1]
    out = []
    for tid, sc in ranked:
        if len(out) >= limit:
            break
        if sc <= 0:
            continue
        if sc < max(0.8, top * 0.075):
            continue
        if evidence.get(tid, 0.0) < 0.7:
            continue
        out.append(tid)
    if not out:
        out = [tid for tid, sc in ranked[:min(3, len(ranked))] if sc > 0]
    return out


def _combined_cats(model, title, cid):
    title_cats = classify_title(title)
    ch = model['channel_cat_prob'].get(cid) or {}
    out = {}
    for tid in set(title_cats) | set(ch):
        rel = min(1.0, title_cats.get(tid, 0.0) / 2.0) + 0.45 * ch.get(tid, 0.0)
        if rel > 0.05:
            out[tid] = min(1.4, rel)
    return out


def _combined_watch_cats(model, w):
    return _combined_cats(model, w['title'], w['channelId'])


def _best_channel_for_topic(model, tid):
    best = None
    for cid, prob in model['channel_cat_prob'].items():
        p = prob.get(tid, 0.0)
        if p < 0.35:
            continue
        title = model['chan_titles'].get(cid, '')
        if not title:
            continue
        if cid not in model['sub_map'] and model['ch_raw'].get(cid, 0.0) <= 0:
            continue
        sc = p * (0.55 + model['aff_norm'].get(cid, 0.0)) * (1.25 if cid in model['sub_map'] else 1.0)
        if best is None or sc > best[0]:
            best = (sc, title)
    return best[1] if best else ''


def _build_home_search_queries(model, topics):
    queries = []
    seen = set()

    def add(q, tid):
        q = clean_field(q, 80).strip()
        if len(q) < 3:
            return
        k = q.lower()
        if k in seen:
            return
        seen.add(k)
        queries.append((q, tid))

    topic_tokens = defaultdict(lambda: defaultdict(float))
    for w in model['watches']:
        title_cats = w['title_cats']
        if not title_cats:
            continue
        toks = _title_tokens(w['title'])
        if not toks:
            continue
        ch = model['channel_cat_prob'].get(w['channelId']) or {}
        for tid in set(title_cats) | set(ch):
            rel = min(1.0, title_cats.get(tid, 0.0) / 1.8) + 0.45 * ch.get(tid, 0.0)
            if rel < 0.25:
                continue
            for t in toks:
                topic_tokens[tid][t] += w['weight'] * rel
    for s in model['subs']:
        prob = model['channel_cat_prob'].get(s['channelId']) or {}
        if not prob:
            continue
        toks = _title_tokens(s.get('title', ''))
        for tid, p in prob.items():
            if p < 0.3:
                continue
            for t in toks:
                topic_tokens[tid][t] += 0.5 * p

    for tid in topics:
        cont = topic_tokens.get(tid) or {}
        ranked = sorted(cont.items(), key=lambda kv: (-kv[1], kv[0]))
        picked = []
        for tok, _score in ranked:
            if tok in picked:
                continue
            picked.append(tok)
            if len(picked) >= 2:
                break
        if picked:
            add(' '.join(picked), tid)
        else:
            title = _best_channel_for_topic(model, tid)
            if title:
                add(title, tid)
            else:
                add(_TOPIC_NAMES.get(tid, tid), tid)

    global_tokens = [t for t, _v in sorted(model['token_norm'].items(), key=lambda kv: (-kv[1], kv[0]))
                     if len(t) >= 3]
    if len(global_tokens) >= 2:
        add(global_tokens[0] + ' ' + global_tokens[1], None)
    if len(global_tokens) >= 4:
        add(global_tokens[2] + ' ' + global_tokens[3], None)
    elif len(global_tokens) == 3:
        add(global_tokens[2], None)
    top_channels = sorted(model['sub_map'].keys(), key=lambda c: -model['aff_norm'].get(c, 0.0))[:1]
    for cid in top_channels:
        title = model['chan_titles'].get(cid, '')
        if title:
            add(title, None)
    return queries[:12]


def _select_seeds(model, topics, rss_cache, now):
    pool = {}
    for w in model['watches']:
        vid = w['videoId']
        cats = _combined_watch_cats(model, w)
        cur = pool.get(vid)
        if cur is None:
            pool[vid] = {
                'videoId': vid, 'title': w['title'], 'channel': w['channel'],
                'channelId': w['channelId'], 'weight': w['weight'], 'cats': cats,
                'order': w['order'], 'local': w['local'], 'source': w['source'],
                'global': False, 'topics': set(),
            }
        else:
            if w['weight'] > cur['weight']:
                cur['weight'] = w['weight']
                cur['title'] = w['title']
                cur['channel'] = w['channel'] or cur['channel']
                cur['channelId'] = cur['channelId'] or w['channelId']
            if w['local']:
                cur['local'] = True
            if len(cats) > len(cur['cats']):
                cur['cats'] = cats
            cur['order'] = min(cur['order'], w['order'])

    # Fresh uploads from subscribed / watched channels are also seed candidates, so watch-next
    # lists start from current videos rather than only from (possibly old) imported history.
    for cid, entries in (rss_cache or {}).items():
        if not valid_channel_id(cid) or not entries:
            continue
        aff = model['aff_norm'].get(cid, 0.0)
        subbed = cid in model['sub_map']
        chan_title = model['chan_titles'].get(cid, '')
        e_list = [e for e in entries if isinstance(e, dict) and valid_video_id(e.get('videoId'))]
        e_list.sort(key=lambda e: -(int(e.get('epoch') or 0)))
        for j, e in enumerate(e_list[:8]):
            ep = int(e.get('epoch') or 0) or 0
            age = max(0.0, (now - ep) / 86400.0) if ep > 0 else 999.0
            if age > 21.0:
                continue
            vid = e['videoId']
            title = clean_field(e.get('title') or '', 300)
            channel = clean_field(e.get('channel') or chan_title or '', 200)
            cats = _combined_cats(model, title, cid)
            weight = (0.65 + 0.85 * aff + (0.25 if subbed else 0.0)) * (1.0 if age <= 7.0 else 0.75)
            cur = pool.get(vid)
            if cur is None:
                pool[vid] = {
                    'videoId': vid, 'title': title, 'channel': channel, 'channelId': cid,
                    'weight': weight, 'cats': cats, 'order': j, 'local': False, 'source': 'rss',
                    'global': False, 'topics': set(),
                }
            else:
                if weight > cur['weight']:
                    cur['weight'] = weight
                    cur['title'] = title
                    cur['channel'] = channel or cur['channel']
                    cur['channelId'] = cur['channelId'] or cid
                if len(cats) > len(cur['cats']):
                    cur['cats'] = cats

    all_seeds = list(pool.values())

    def seed_score(s):
        bonus = 1.15 if s.get('source') == 'rss' else (1.25 if s.get('local') else 1.0)
        return s['weight'] * bonus

    all_seeds.sort(key=lambda s: (-seed_score(s), s['order']))

    def ch_key(s):
        return s['channelId'] or ('t:' + _canon_channel(s['channel']))

    def primary_cat(s):
        cats = s['cats']
        if not cats:
            return ''
        return max(cats.items(), key=lambda kv: kv[1])[0]

    selected = []
    selected_ids = set()
    ch_count = Counter()
    cat_count = Counter()
    for maxcat in (2, 3):
        for s in all_seeds:
            if len(selected) >= 6:
                break
            if s['videoId'] in selected_ids:
                continue
            ck = ch_key(s)
            if ch_count[ck] >= 2:
                continue
            pc = primary_cat(s)
            if pc and cat_count[pc] >= maxcat:
                continue
            ns = dict(s)
            ns['global'] = True
            ns['topics'] = set()
            selected.append(ns)
            selected_ids.add(s['videoId'])
            ch_count[ck] += 1
            if pc:
                cat_count[pc] += 1
        if len(selected) >= 6:
            break
    if len(selected) < 6:
        for s in all_seeds:
            if len(selected) >= 6:
                break
            if s['videoId'] in selected_ids:
                continue
            ck = ch_key(s)
            if ch_count[ck] >= 2:
                continue
            ns = dict(s)
            ns['global'] = True
            ns['topics'] = set()
            selected.append(ns)
            selected_ids.add(s['videoId'])
            ch_count[ck] += 1

    by_id = {s['videoId']: s for s in selected}
    new_slots = 6
    for tid in topics:
        if new_slots <= 0:
            break
        ranked = [s for s in all_seeds if s['cats'].get(tid, 0.0) >= 0.38]
        ranked.sort(key=lambda s: (-(seed_score(s) * (0.55 + s['cats'].get(tid, 0.0))), s['order']))
        picks = 0
        for cand in ranked:
            if picks >= 2:
                break
            vid = cand['videoId']
            if vid in by_id:
                if tid not in by_id[vid]['topics']:
                    by_id[vid]['topics'].add(tid)
                    picks += 1
                continue
            if new_slots <= 0:
                break
            ns = dict(cand)
            ns['global'] = False
            ns['topics'] = {tid}
            selected.append(ns)
            by_id[vid] = ns
            selected_ids.add(vid)
            new_slots -= 1
            picks += 1
    return selected


def _fetch_lists(args, fn, workers=16):
    if not args:
        return []
    out = [[] for _ in args]
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        futs = {ex.submit(fn, a): i for i, a in enumerate(args)}
        for fut in concurrent.futures.as_completed(futs):
            i = futs[fut]
            try:
                r = fut.result()
                out[i] = r if isinstance(r, list) else []
            except Exception:
                out[i] = []
    return out


def _fetch_related_and_search(seeds, search_queries, workers=24):
    rel_out = [[] for _ in seeds]
    search_out = [[] for _ in search_queries]
    if not seeds and not search_queries:
        return rel_out, search_out
    with concurrent.futures.ThreadPoolExecutor(max_workers=workers) as ex:
        rel_futs = {ex.submit(fetch_related, s['videoId']): i for i, s in enumerate(seeds)}
        search_futs = {ex.submit(fetch_search, q, SEARCH_RECENT_PARAMS): i
                       for i, (q, _tid) in enumerate(search_queries)}
        for fut in concurrent.futures.as_completed(list(rel_futs.keys()) + list(search_futs.keys())):
            try:
                r = fut.result()
                r = r if isinstance(r, list) else []
            except Exception:
                r = []
            if fut in rel_futs:
                rel_out[rel_futs[fut]] = r
            else:
                search_out[search_futs[fut]] = r
    return rel_out, search_out


def _collect_candidates(model, rss_cache, seeds_with_lists, search_with_lists, now, interest_norm):
    cands = {}
    watched = model['watched_ids']

    def upsert(item, cid_hint=''):
        vid = item.get('videoId') or ''
        if not valid_video_id(vid) or vid in watched:
            return None
        cur = cands.get(vid)
        title = clean_field(item.get('title') or '', 300)
        if cur is None:
            cur = {
                'videoId': vid, 'title': title or vid,
                'channel': clean_field(item.get('channel') or '', 200),
                'channelId': '', 'duration': clean_field(item.get('duration') or '', 20),
                'views': clean_field(item.get('views') or '', 60),
                'published': clean_field(item.get('published') or '', 80),
                'epoch': int(item.get('epoch') or 0) or 0,
                'sources': set(), 'related': [], 'rss': [], 'search': [],
            }
            cands[vid] = cur
        else:
            if title and (not cur['title'] or cur['title'] == vid):
                cur['title'] = title
            if not cur['channel'] and item.get('channel'):
                cur['channel'] = clean_field(item.get('channel') or '', 200)
            for k, lim in (('duration', 20), ('views', 60), ('published', 80)):
                if not cur[k] and item.get(k):
                    cur[k] = clean_field(item.get(k) or '', lim)
            ep = int(item.get('epoch') or 0) or 0
            if ep and ep > cur['epoch']:
                cur['epoch'] = ep
        cid = item.get('channelId') or cid_hint or ''
        if not valid_channel_id(cid):
            cid = _resolve_channel_id(model, '', item.get('channel') or '')
        if valid_channel_id(cid) and not cur['channelId']:
            cur['channelId'] = cid
        return cur

    for seed, rel in seeds_with_lists:
        for rank, item in enumerate(rel or []):
            if not isinstance(item, dict):
                continue
            age = _parse_published_age_days(item.get('published') or '')
            if age is None or age > HOME_MAX_AGE_DAYS:
                continue
            c = upsert(item)
            if not c:
                continue
            c['sources'].add('related')
            c['related'].append({
                'seed': seed['videoId'], 'global': bool(seed.get('global')), 'rank': rank,
                'weight': float(seed.get('weight') or 0.5),
                'topics': set(seed.get('topics') or ()),
            })

    for cid, entries in (rss_cache or {}).items():
        if not valid_channel_id(cid) or not entries:
            continue
        subbed = cid in model['sub_map']
        a = model['aff_norm'].get(cid, 0.0)
        if subbed:
            strength = max(0.45, min(1.55, 0.38 + 1.15 * a))
            base = 2.0
        else:
            strength = max(0.28, min(1.45, 0.28 + 1.1 * a))
            base = 0.85
        e_list = [e for e in entries if isinstance(e, dict) and valid_video_id(e.get('videoId'))]
        e_list.sort(key=lambda e: -(int(e.get('epoch') or 0)))
        chan_title = model['chan_titles'].get(cid, '')
        for j, e in enumerate(e_list[:15]):
            ep = int(e.get('epoch') or 0) or 0
            age = max(0.0, (now - ep) / 86400.0) if ep > 0 else _parse_published_age_days(e.get('published') or '')
            if age is None or age > HOME_MAX_AGE_DAYS:
                continue
            item = dict(e)
            if not item.get('channel') and chan_title:
                item['channel'] = chan_title
            c = upsert(item, cid_hint=cid)
            if not c:
                continue
            if not c['channel'] and chan_title:
                c['channel'] = chan_title
            c['sources'].add('subscription' if subbed else 'channel')
            c['rss'].append({'channelId': cid, 'rank': j, 'sub': subbed, 'strength': strength, 'base': base})
            if ep > 0 and ep > c['epoch']:
                c['epoch'] = ep
                c['published'] = clean_field(e.get('published') or fmt_relative(ep), 80)

    for (query, tid), items in search_with_lists:
        for rank, item in enumerate(items or []):
            if not isinstance(item, dict):
                continue
            age = _parse_published_age_days(item.get('published') or '')
            if age is None or age > HOME_MAX_AGE_DAYS:
                continue
            c = upsert(item)
            if not c:
                continue
            c['sources'].add('search')
            c['search'].append({'query': query, 'topic': tid, 'rank': rank})

    token_norm = model['token_norm']
    for vid in list(cands.keys()):
        c = cands[vid]
        age = None
        if c['epoch'] > 0:
            age = max(0.0, (now - c['epoch']) / 86400.0)
        if age is None:
            age = _parse_published_age_days(c['published'])
        if age is None or age > HOME_MAX_AGE_DAYS:
            del cands[vid]
            continue
        c['age_days'] = age
        title_cats = classify_title(c['title'])
        c['title_cats'] = title_cats
        ch_prob = model['channel_cat_prob'].get(c['channelId']) or {}
        hint = {}
        related_score = 0.0
        for h in c['related']:
            seed_strength = min(1.5, 0.42 + 0.6 * max(0.0, h['weight']))
            rank_f = max(0.22, 1.0 - h['rank'] * 0.06)
            base = 2.25 if h['global'] else 1.45
            related_score += base * seed_strength * rank_f
            for tid in h['topics']:
                if hint.get(tid, 0.0) < 0.9:
                    hint[tid] = 0.9
        rss_score = 0.0
        for hr in c['rss']:
            rank_f = max(0.25, 1.0 - hr['rank'] * 0.06)
            rss_score += hr['base'] * hr['strength'] * rank_f
        search_score = 0.0
        for hs in c['search']:
            rank_f = max(0.25, 1.0 - hs['rank'] * 0.05)
            search_score += (1.9 if hs['topic'] else 1.35) * rank_f
            tid = hs['topic']
            if tid and hint.get(tid, 0.0) < 0.7:
                hint[tid] = 0.7
        rels = {}
        for tid in set(title_cats) | set(ch_prob) | set(hint):
            title_rel = min(1.0, title_cats.get(tid, 0.0) / 1.8)
            ch_rel = min(1.0, ch_prob.get(tid, 0.0) * 1.25)
            hint_rel = hint.get(tid, 0.0)
            rel = min(1.5, title_rel + 0.55 * ch_rel + 0.5 * hint_rel)
            if rel > 0.04:
                rels[tid] = rel
        c['cats_rel'] = rels
        c['primary_cat'] = max(rels.items(), key=lambda kv: kv[1])[0] if rels else ''
        toks = _title_tokens(c['title'])
        tok_vals = sorted((token_norm[t] for t in toks if t in token_norm), reverse=True)[:4]
        token_sim = min(1.5, sum(tok_vals) / 2.0) if tok_vals else 0.0
        cid = c['channelId']
        aff = model['aff_norm'].get(cid, 0.0)
        subscribed = cid in model['sub_map']
        c['watched_channel'] = bool(cid and (subscribed or model['ch_raw'].get(cid, 0.0) > 0))
        views = _parse_view_count(c['views'])
        pop_bonus = min(0.45, 0.11 * math.log10(views + 10.0)) if views > 0 else 0.0
        base_score = (related_score + rss_score + search_score + 1.5 * aff +
                      (0.5 if subscribed else 0.0) + 0.75 * token_sim + pop_bonus)
        best_interest = 0.0
        for tid, rel in rels.items():
            v = rel * interest_norm.get(tid, 0.0)
            if v > best_interest:
                best_interest = v
        base_score += 1.0 * min(1.0, best_interest)
        recency = HOME_RECENCY_BONUS * math.exp(-age / HOME_RECENCY_TAU_DAYS)
        c['recency_score'] = recency
        c['base_score'] = base_score + recency
        c['token_sim'] = token_sim
        c['related_score'] = related_score
        c['rss_score'] = rss_score
        c['search_score'] = search_score
    return cands


def _select_ranked(scored, limit, ch_cap_first=2, cat_cap_first=None, ch_cap_second=3, picked=None):
    if picked is None:
        picked = []
    picked_ids = {c['videoId'] for c in picked}
    ch_count = Counter()
    cat_count = Counter()

    def ch_key(c):
        return c.get('channelId') or ('t:' + _canon_channel(c.get('channel', '')))

    for c in picked:
        ch_count[ch_key(c)] += 1
        pc = c.get('primary_cat') or ''
        if pc:
            cat_count[pc] += 1

    def add(c):
        picked.append(c)
        picked_ids.add(c['videoId'])
        ch_count[ch_key(c)] += 1
        pc = c.get('primary_cat') or ''
        if pc:
            cat_count[pc] += 1

    for c in scored:
        if len(picked) >= limit:
            break
        if c['videoId'] in picked_ids:
            continue
        if ch_count[ch_key(c)] >= ch_cap_first:
            continue
        pc = c.get('primary_cat') or ''
        if cat_cap_first is not None and pc and cat_count[pc] >= cat_cap_first:
            continue
        add(c)
    for c in scored:
        if len(picked) >= limit:
            break
        if c['videoId'] in picked_ids:
            continue
        if ch_count[ch_key(c)] >= ch_cap_second:
            continue
        add(c)
    for c in scored:
        if len(picked) >= limit:
            break
        if c['videoId'] in picked_ids:
            continue
        add(c)
    return picked


def _select_recent_tiered(sorted_items, limit, ch_cap_first=2, cat_frac=None, ch_cap_second=3,
                          min_primary=None):
    picked = []

    def fill_tier(max_age):
        tier = [c for c in sorted_items if c.get('age_days', 9999.0) <= max_age]
        if not tier:
            return
        cat_cap = None
        if cat_frac is not None:
            remaining = limit - len(picked)
            cat_cap = max(4, int(remaining * cat_frac))
        _select_ranked(tier, limit, ch_cap_first=ch_cap_first, cat_cap_first=cat_cap,
                       ch_cap_second=ch_cap_second, picked=picked)

    for max_age in (HOME_IDEAL_AGE_DAYS, HOME_FRESH_AGE_DAYS):
        if len(picked) >= limit:
            break
        fill_tier(max_age)
    target = min_primary if min_primary is not None else limit
    if len(picked) < target and len(picked) < limit:
        fill_tier(HOME_MAX_AGE_DAYS)
    return picked


def _select_for_you(sorted_items, limit, ch_cap_first=2, cat_frac=0.32, ch_cap_second=3):
    # Explicit tiers: latest uploads from watched/subscribed channels first, then older/missed
    # uploads from those channels, then similar-content candidates from other channels. The
    # discovery tail never comes before a watched-channel pick, and unseen channels never fill
    # the top of For You.
    picked = []
    if limit <= 0:
        return picked
    watched = [c for c in sorted_items if c.get('watched_channel')]
    fresh = [c for c in watched if c.get('age_days', 9999.0) <= HOME_IDEAL_AGE_DAYS]
    older = [c for c in watched if c.get('age_days', 9999.0) > HOME_IDEAL_AGE_DAYS]
    similar = [c for c in sorted_items if not c.get('watched_channel')]

    discovery_reserve = min(max(1, int(round(limit * FOR_YOU_DISCOVERY_FRAC))), len(similar))
    watched_target = max(0, limit - discovery_reserve)
    fresh_target = min(watched_target, max(1, int(round(limit * FOR_YOU_LATEST_FRAC))))

    def take(pool, target):
        if not pool or len(picked) >= target:
            return
        remaining = target - len(picked)
        cat_cap = max(4, int(remaining * cat_frac)) if cat_frac is not None else None
        _select_ranked(pool, target, ch_cap_first=ch_cap_first, cat_cap_first=cat_cap,
                       ch_cap_second=ch_cap_second, picked=picked)

    take(fresh, fresh_target)
    take(older, watched_target)
    take(fresh, watched_target)
    take(similar, limit)
    return picked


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


def load_blocked_channels(state_dir):
    ids = set()
    names = set()
    for p in read_tsv_lines(os.path.join(state_dir, BLOCKED_FILE)):
        if p and valid_channel_id(p[0]):
            ids.add(p[0])
            if len(p) > 1 and p[1].strip():
                c = _canon_channel(p[1])
                if c:
                    names.add(c)
    return ids, names


_BLOCKED_TOPIC_TOKEN_RE = re.compile(r'[^0-9A-Za-z\u0080-\U0010ffff]+')


def _blocked_topic_tokens(s):
    if not s:
        return ()
    return tuple(_BLOCKED_TOPIC_TOKEN_RE.sub(' ', str(s).lower()).split())


def load_blocked_topics(state_dir):
    out = []
    seen = set()
    for p in read_tsv_lines(os.path.join(state_dir, BLOCKED_TOPICS_FILE)):
        raw = p[0] if p else ''
        toks = _blocked_topic_tokens(raw)
        if not toks or toks in seen:
            continue
        seen.add(toks)
        out.append(toks)
        if len(out) >= 500:
            break
    return out


def _blocked_topic_pair_match(candidate, keyword, last):
    if candidate == keyword:
        return True
    if not last:
        return False
    shorter = min(len(candidate), len(keyword))
    if shorter < 4:
        return False
    return candidate.startswith(keyword) or keyword.startswith(candidate)


def _blocked_topic_tokens_match(text_tokens, keyword_tokens):
    if not keyword_tokens or len(text_tokens) < len(keyword_tokens):
        return False
    k = len(keyword_tokens)
    for i in range(len(text_tokens) - k + 1):
        ok = True
        for j in range(k):
            if not _blocked_topic_pair_match(text_tokens[i + j], keyword_tokens[j], j + 1 == k):
                ok = False
                break
        if ok:
            return True
    return False


def _blocked_topic_matches_text(text, blocked_topics):
    if not blocked_topics or not text:
        return False
    toks = _blocked_topic_tokens(text)
    if not toks:
        return False
    return any(_blocked_topic_tokens_match(toks, kw) for kw in blocked_topics)


def _blocked_topic_matches_item(item, blocked_topics):
    if not blocked_topics or not isinstance(item, dict):
        return False
    for key in ('title', 'channel', 'snippet', 'description'):
        val = item.get(key)
        if isinstance(val, str) and val and _blocked_topic_matches_text(val, blocked_topics):
            return True
    return False


def _blocked_topic_category_ids(blocked_topics):
    out = set()
    if not blocked_topics:
        return out
    for tid, name, _raw in _TOPIC_SPECS:
        name_toks = _blocked_topic_tokens(name)
        id_toks = _blocked_topic_tokens(tid)
        for kw in blocked_topics:
            if _blocked_topic_tokens_match(name_toks, kw) or _blocked_topic_tokens_match(id_toks, kw):
                out.add(tid)
                break
    return out


def _blocked_topic_matches_candidate(cand, blocked_topics, blocked_cats):
    if _blocked_topic_matches_item(cand, blocked_topics):
        return True
    if blocked_cats:
        if cand.get('primary_cat') in blocked_cats:
            return True
        for tid, rel in (cand.get('cats_rel') or {}).items():
            if tid in blocked_cats and rel >= 0.5:
                return True
    return False


def load_profile_inputs(state_dir, include_account=False):
    subs = []
    seen_subs = set()
    subs_files = ['imported_subs.tsv']
    if include_account:
        subs_files.insert(0, 'account_subs.tsv')
    for name in subs_files:
        for p in read_tsv_lines(os.path.join(state_dir, name)):
            if len(p) >= 3 and valid_channel_id(p[0]) and p[0] not in seen_subs:
                seen_subs.add(p[0])
                subs.append({'channelId': p[0], 'title': p[1], 'url': p[2]})
    hist = []
    hist_files = ['imported_history.tsv']
    if include_account:
        hist_files.insert(0, 'account_history.tsv')
    for name in hist_files:
        for p in read_tsv_lines(os.path.join(state_dir, name)):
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
    library = []
    for p in read_tsv_lines(os.path.join(state_dir, 'library.tsv')):
        if len(p) >= 5 and p[0] in ('liked', 'saved') and valid_video_id(p[1]):
            library.append({'kind': p[0], 'videoId': p[1], 'title': p[3], 'channel': p[4]})
    return subs, hist, local, library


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
    blocked_ids, blocked_names = load_blocked_channels(state_dir)
    blocked_topics = load_blocked_topics(state_dir)
    blocked_topic_cats = _blocked_topic_category_ids(blocked_topics)
    if not subs:
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write('# built=%d subs=0 channels=0 items=0 durations=1\n' % now)
        os.replace(tmp, out_path)
        return {'items': 0, 'channels': 0, 'durations': 0}
    weights = subscription_feed_weights(subs, hist, local)
    ranked = sorted(subs, key=lambda s: (-weights.get(s['channelId'], 0.0),
                                         (s.get('title') or '').lower(), s['channelId']))
    selected = []
    seen_ch = set()
    for s in ranked:
        cid = s['channelId']
        if cid in seen_ch or cid in blocked_ids:
            continue
        if blocked_topics and _blocked_topic_matches_text(s.get('title') or '', blocked_topics):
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
        with concurrent.futures.ThreadPoolExecutor(max_workers=32) as ex:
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
        if cid in blocked_ids or _canon_channel(s.get('title') or '') in blocked_names:
            continue
        entries = cache.get(cid) or []
        entries = [e for e in entries if isinstance(e, dict) and valid_video_id(e.get('videoId'))]
        entries.sort(key=lambda x: -(x.get('epoch', 0) or 0))
        aff = min(15.0, weights.get(cid, 0.0) * 0.55)
        for j, e in enumerate(entries):
            if blocked_topics and _blocked_topic_matches_item(e, blocked_topics):
                continue
            if blocked_topic_cats and any(tid in blocked_topic_cats for tid in classify_title(e.get('title') or '')):
                continue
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
    durations_added = fill_missing_durations(picked)
    if durations_added:
        picked_durs = {it.get('videoId'): it.get('duration') for it in picked
                       if isinstance(it, dict) and it.get('duration')}
        for entries in cache.values():
            if not isinstance(entries, list):
                continue
            for e in entries:
                if isinstance(e, dict) and e.get('videoId') in picked_durs and not e.get('duration'):
                    e['duration'] = picked_durs[e['videoId']]
    with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
        f.write('# built=%d subs=%d channels=%d items=%d durations=1\n' % (now, len(subs), len(selected), len(picked)))
        for c in picked:
            f.write('%s\t%s\t%s\t%s\t%s\t%s\t%s\n' % (
                c['videoId'], clean_field(c.get('title', ''), 300), clean_field(c.get('channel', ''), 200),
                clean_field(c.get('channelId', ''), 40), clean_field(c.get('duration', ''), 20),
                clean_field(c.get('views', ''), 60), clean_field(c.get('published', ''), 80)))
    os.replace(tmp, out_path)
    return {'items': len(picked), 'channels': len(selected), 'durations': durations_added}


def load_rss_cache(state_dir):
    path = os.path.join(state_dir, RSS_CACHE_FILE)
    out = {}
    try:
        with open(path, 'r', encoding='utf-8') as f:
            data = json.load(f)
    except Exception:
        return out
    chans = data.get('channels') if isinstance(data, dict) else None
    if not isinstance(chans, dict):
        return out
    for cid, rec in chans.items():
        if not valid_channel_id(cid) or not isinstance(rec, dict):
            continue
        t = rec.get('t')
        items = rec.get('items')
        if not isinstance(t, (int, float)) or not isinstance(items, list):
            continue
        clean = []
        for e in items[:RSS_CACHE_MAX_ITEMS]:
            if not isinstance(e, dict):
                continue
            vid = e.get('videoId') or ''
            if not valid_video_id(vid):
                continue
            ep = int(e.get('epoch') or 0) or 0
            clean.append({
                'videoId': vid,
                'title': clean_field(e.get('title') or '', 300),
                'channel': clean_field(e.get('channel') or '', 200),
                'channelId': cid,
                'duration': clean_field(e.get('duration') or '', 20),
                'views': clean_field(e.get('views') or '', 60),
                'published': clean_field(e.get('published') or (fmt_relative(ep) if ep else ''), 80),
                'epoch': ep,
            })
        out[cid] = {'t': int(t), 'items': clean}
    return out


def save_rss_cache(state_dir, cache):
    chans = {}
    for cid, rec in (cache or {}).items():
        if not valid_channel_id(cid) or not isinstance(rec, dict):
            continue
        items = []
        for e in (rec.get('items') or [])[:RSS_CACHE_MAX_ITEMS]:
            if not isinstance(e, dict) or not valid_video_id(e.get('videoId')):
                continue
            items.append({
                'videoId': e.get('videoId'), 'title': e.get('title') or '',
                'channel': e.get('channel') or '', 'channelId': cid,
                'duration': e.get('duration') or '', 'views': e.get('views') or '',
                'published': e.get('published') or '', 'epoch': int(e.get('epoch') or 0) or 0,
            })
        chans[cid] = {'t': int(rec.get('t') or 0), 'items': items}
    path = os.path.join(state_dir, RSS_CACHE_FILE)
    tmp = path + '.tmp'
    try:
        data = json.dumps({'version': 1, 'channels': chans}, separators=(',', ':'), ensure_ascii=False)
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(data)
        os.replace(tmp, path)
    except Exception:
        try:
            os.unlink(tmp)
        except Exception:
            pass


def load_link_cache(state_dir):
    out = {'related': {}, 'search': {}}
    path = os.path.join(state_dir, LINK_CACHE_FILE)
    try:
        with open(path, 'r', encoding='utf-8') as f:
            data = json.load(f)
    except Exception:
        return out
    if not isinstance(data, dict):
        return out
    for section in ('related', 'search'):
        chans = data.get(section)
        if not isinstance(chans, dict):
            continue
        for key, rec in chans.items():
            if not isinstance(key, str) or not key or len(key) > 300 or not isinstance(rec, dict):
                continue
            t = rec.get('t')
            items = rec.get('items')
            if not isinstance(t, (int, float)) or not isinstance(items, list):
                continue
            clean = []
            for e in items[:LINK_CACHE_MAX_ITEMS]:
                if not isinstance(e, dict):
                    continue
                vid = e.get('videoId') or ''
                if not valid_video_id(vid):
                    continue
                clean.append({
                    'videoId': vid,
                    'title': clean_field(e.get('title') or '', 300),
                    'channel': clean_field(e.get('channel') or '', 200),
                    'channelId': e.get('channelId') if valid_channel_id(e.get('channelId') or '') else '',
                    'duration': clean_field(e.get('duration') or '', 20),
                    'views': clean_field(e.get('views') or '', 60),
                    'published': clean_field(e.get('published') or '', 80),
                })
            out[section][key] = {'t': int(t), 'items': clean}
    return out


def load_video_meta_cache(state_dir):
    out = {}
    path = os.path.join(state_dir, META_CACHE_FILE)
    try:
        with open(path, 'r', encoding='utf-8') as f:
            data = json.load(f)
    except Exception:
        return out
    videos = data.get('videos') if isinstance(data, dict) else None
    if not isinstance(videos, dict):
        return out
    for vid, rec in videos.items():
        if not valid_video_id(vid) or not isinstance(rec, dict):
            continue
        try:
            t = int(rec.get('t') or 0)
        except Exception:
            t = 0
        if t <= 0:
            continue
        dur = clean_field(rec.get('d') or rec.get('duration') or '', 20)
        short = bool(rec.get('s') or rec.get('short'))
        out[vid] = {'t': t, 'd': dur, 's': 1 if short else 0}
    return out


def save_video_meta_cache(state_dir, cache):
    rows = []
    for vid, rec in (cache or {}).items():
        if not valid_video_id(vid) or not isinstance(rec, dict):
            continue
        t = int(rec.get('t') or 0) or 0
        if t <= 0:
            continue
        rows.append((t, vid, {
            't': t,
            'd': clean_field(rec.get('d') or rec.get('duration') or '', 20),
            's': 1 if (rec.get('s') or rec.get('short')) else 0,
        }))
    rows.sort(key=lambda x: (-x[0], x[1]))
    videos = {vid: rec for _t, vid, rec in rows[:META_CACHE_MAX_ITEMS]}
    path = os.path.join(state_dir, META_CACHE_FILE)
    tmp = path + '.tmp'
    try:
        data = json.dumps({'version': 1, 'videos': videos}, separators=(',', ':'), ensure_ascii=False)
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(data)
        os.replace(tmp, path)
    except Exception:
        try:
            os.unlink(tmp)
        except Exception:
            pass


def save_link_cache(state_dir, related, search):
    def clean_map(mp):
        out = {}
        for key, rec in (mp or {}).items():
            if not isinstance(key, str) or not key or len(key) > 300 or not isinstance(rec, dict):
                continue
            items = []
            for e in (rec.get('items') or [])[:LINK_CACHE_MAX_ITEMS]:
                if not isinstance(e, dict) or not valid_video_id(e.get('videoId')):
                    continue
                items.append({
                    'videoId': e.get('videoId'), 'title': e.get('title') or '',
                    'channel': e.get('channel') or '',
                    'channelId': e.get('channelId') if valid_channel_id(e.get('channelId') or '') else '',
                    'duration': e.get('duration') or '', 'views': e.get('views') or '',
                    'published': e.get('published') or '',
                })
            out[key] = {'t': int(rec.get('t') or 0), 'items': items}
        return out
    path = os.path.join(state_dir, LINK_CACHE_FILE)
    tmp = path + '.tmp'
    try:
        data = json.dumps({'version': 1, 'related': clean_map(related), 'search': clean_map(search)},
                          separators=(',', ':'), ensure_ascii=False)
        with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
            f.write(data)
        os.replace(tmp, path)
    except Exception:
        try:
            os.unlink(tmp)
        except Exception:
            pass


def _clone_model_for_finalize(model):
    m = dict(model)
    m['ch_cat_raw'] = defaultdict(lambda: defaultdict(float),
                                  {cid: defaultdict(float, cats) for cid, cats in model['ch_cat_raw'].items()})
    m['chan_titles'] = dict(model['chan_titles'])
    m['name_map'] = dict(model['name_map'])
    m['channel_cat_prob'] = {}
    return m


def build_recommendations(state_dir, include_account=False, force_refresh=False):
    now = int(time.time())
    _CLASSIFY_CACHE.clear()
    _NORM_CACHE.clear()
    subs, hist, local, library = load_profile_inputs(state_dir, include_account=include_account)
    blocked_ids, blocked_names = load_blocked_channels(state_dir)
    blocked_topics = load_blocked_topics(state_dir)
    blocked_topic_cats = _blocked_topic_category_ids(blocked_topics)
    if blocked_topics:
        hist = [h for h in hist if not _blocked_topic_matches_item(h, blocked_topics)]
        local = [h for h in local if not _blocked_topic_matches_item(h, blocked_topics)]
        library = [h for h in library if not _blocked_topic_matches_item(h, blocked_topics)]
    if not subs and not hist:
        try:
            build_subscription_feed(state_dir, subs, hist, local, {})
        except Exception:
            pass
        return {'subs': len(subs), 'history': len(hist), 'items': 0, 'topics': 0}

    model = _build_profile_model(subs, hist, local, library, now)

    # Fetch subscription RSS for the same channels the Subscriptions feed ranks, plus recent
    # uploads from the most-watched channels in history (subscribed or not). One fetch serves the
    # subscription feed, channel/topic classification, and recommendation candidates. Results are
    # cached locally: a refresh re-fetches the most relevant channels and reuses the rest until
    # the cache expires, so the expensive 100+ channel fan-out only happens on a cold cache.
    feed_weights = subscription_feed_weights(subs, hist, local)
    feed_ranked = sorted(subs, key=lambda s: (-feed_weights.get(s['channelId'], 0.0),
                                              (s.get('title') or '').lower(), s['channelId']))
    feed_cids = []
    seen_cids = set()
    for s in feed_ranked:
        cid = s['channelId']
        if cid in seen_cids or cid in blocked_ids:
            continue
        if blocked_topics and _blocked_topic_matches_text(s.get('title') or '', blocked_topics):
            continue
        seen_cids.add(cid)
        feed_cids.append(cid)
        if len(feed_cids) >= 180:
            break
    rss_order = list(feed_cids)
    hist_cids = sorted([cid for cid in model['ch_raw'].keys()
                        if cid not in model['sub_map'] and cid not in blocked_ids],
                       key=lambda cid: -model['ch_raw'].get(cid, 0.0))[:16]
    hist_extra = []
    for cid in hist_cids:
        if cid not in seen_cids:
            seen_cids.add(cid)
            rss_order.append(cid)
            hist_extra.append(cid)
    always = set(feed_cids[:RSS_ALWAYS_REFRESH]) | set(hist_extra[:RSS_HISTORY_ALWAYS_REFRESH])

    cached = load_rss_cache(state_dir)
    rss_cache = {}
    plan_rss = {}
    fetch_order = []
    for cid in rss_order:
        rec = cached.get(cid)
        items = rec.get('items') if rec else None
        fetched_at = int(rec.get('t') or 0) if rec else 0
        has = rec is not None and isinstance(items, list)
        if has and items:
            plan_rss[cid] = items
        ttl = RSS_CACHE_TTL_SEC if (has and items) else RSS_CACHE_FAIL_TTL_SEC
        fresh = has and not force_refresh and fetched_at <= now + 300 and now - fetched_at < ttl
        forced = force_refresh or (cid in always and not (has and fetched_at <= now + 300 and
                                                          now - fetched_at < RSS_FORCE_MIN_AGE_SEC))
        if forced or not fresh:
            fetch_order.append(cid)
        else:
            rss_cache[cid] = items
    # Refresh the important channels first when the pool is smaller than the cold-cache list.
    fetch_order.sort(key=lambda cid: 0 if cid in always else 1)

    def store_rss_results(fetched_map):
        for cid in fetch_order:
            old_rec = cached.get(cid)
            old_items = old_rec.get('items') if old_rec and isinstance(old_rec.get('items'), list) else []
            new_items = fetched_map.get(cid)
            if not isinstance(new_items, list):
                new_items = []
            if new_items:
                old_durs = {}
                for e in old_items:
                    if isinstance(e, dict) and e.get('duration') and valid_video_id(e.get('videoId')):
                        old_durs[e['videoId']] = e['duration']
                if old_durs:
                    for e in new_items:
                        if isinstance(e, dict) and not e.get('duration') and e.get('videoId') in old_durs:
                            e['duration'] = old_durs[e['videoId']]
                cached[cid] = {'t': now, 'items': new_items}
            elif old_items:
                cached[cid] = {'t': now, 'items': old_items}
            else:
                cached[cid] = {'t': now, 'items': []}
        for cid in rss_order:
            rec = cached.get(cid)
            items = rec.get('items') if rec and isinstance(rec.get('items'), list) else []
            rss_cache[cid] = items
            if items:
                plan_rss[cid] = items
            else:
                plan_rss.pop(cid, None)
        save_rss_cache(state_dir, {cid: cached[cid] for cid in rss_order if cid in cached})

    # Without any cached upload feeds (first import), fetch feeds first so channel categories,
    # topics and seeds are built from real uploads. Later refreshes reuse the cache for planning
    # and overlap the important feed refresh with watch-next/search requests.
    rss_saved = False
    if not plan_rss and fetch_order:
        cold_order = list(fetch_order)
        cold_lists = _fetch_lists(cold_order, fetch_rss, workers=32)
        store_rss_results({cid: entries for cid, entries in zip(cold_order, cold_lists)})
        fetch_order = []
        rss_saved = True

    plan_model = _clone_model_for_finalize(model)
    _finalize_channel_categories(plan_model, plan_rss, now)
    plan_scores, plan_evidence = _compute_topic_scores(plan_model)
    plan_topics = [tid for tid in _pick_topics(plan_scores, plan_evidence, limit=9)
                   if tid not in blocked_topic_cats]
    plan_seeds = _select_seeds(plan_model, plan_topics, plan_rss, now)
    search_queries = _build_home_search_queries(plan_model, plan_topics)
    if blocked_topics:
        def seed_blocked(s):
            if _blocked_topic_matches_item(s, blocked_topics):
                return True
            cats = s.get('cats') or {}
            return bool(blocked_topic_cats and cats and max(cats.items(), key=lambda kv: kv[1])[0] in blocked_topic_cats)
        plan_seeds = [s for s in plan_seeds if not seed_blocked(s)]
        search_queries = [q for q in search_queries
                          if not _blocked_topic_matches_text(q[0], blocked_topics)]

    link_cached = load_link_cache(state_dir)
    cached_rel = link_cached.get('related') or {}
    cached_search = link_cached.get('search') or {}
    rel_lists = [None] * len(plan_seeds)
    search_lists = [None] * len(search_queries)
    fetch_seeds = []
    fetch_queries = []
    new_related = {}
    new_search = {}
    for i, s in enumerate(plan_seeds):
        rec = cached_rel.get(s['videoId'])
        items = rec.get('items') if rec else None
        has = rec is not None and isinstance(items, list)
        t = int(rec.get('t') or 0) if rec else 0
        ttl = LINK_CACHE_TTL_SEC if (has and items) else LINK_CACHE_FAIL_TTL_SEC
        if not force_refresh and has and t <= now + 300 and now - t < ttl:
            rel_lists[i] = items
            new_related[s['videoId']] = {'t': t, 'items': items}
        else:
            fetch_seeds.append((i, s))
    for i, (q, _tid) in enumerate(search_queries):
        rec = cached_search.get(q)
        items = rec.get('items') if rec else None
        has = rec is not None and isinstance(items, list)
        t = int(rec.get('t') or 0) if rec else 0
        ttl = LINK_CACHE_TTL_SEC if (has and items) else LINK_CACHE_FAIL_TTL_SEC
        if not force_refresh and has and t <= now + 300 and now - t < ttl:
            search_lists[i] = items
            new_search[q] = {'t': t, 'items': items}
        else:
            fetch_queries.append((i, (q, _tid)))

    if fetch_order or fetch_seeds or fetch_queries:
        holder = {}

        def run_rss():
            try:
                holder['rss'] = _fetch_lists(fetch_order, fetch_rss, workers=32) if fetch_order else []
            except Exception:
                holder['rss'] = [[] for _ in fetch_order]

        def run_links():
            if not fetch_seeds and not fetch_queries:
                holder['links'] = ([], [])
                return
            try:
                holder['links'] = _fetch_related_and_search(
                    [s for _i, s in fetch_seeds], [q for _i, q in fetch_queries], workers=24)
            except Exception:
                holder['links'] = ([[] for _ in fetch_seeds], [[] for _ in fetch_queries])

        threads = []
        if fetch_order:
            threads.append(threading.Thread(target=run_rss, daemon=True))
        if fetch_seeds or fetch_queries:
            threads.append(threading.Thread(target=run_links, daemon=True))
        for th in threads:
            th.start()
        for th in threads:
            th.join()
        rss_lists = holder.get('rss') or ([[] for _ in fetch_order] if fetch_order else [])
        frel, fsearch = holder.get('links') or ([[] for _ in fetch_seeds], [[] for _ in fetch_queries])
        if fetch_order:
            fetched = {cid: entries for cid, entries in zip(fetch_order, rss_lists)}
            store_rss_results(fetched)
            rss_saved = True
        for (i, s), items in zip(fetch_seeds, frel):
            items = items if isinstance(items, list) else []
            if not items:
                old = cached_rel.get(s['videoId'])
                old_items = old.get('items') if old and isinstance(old.get('items'), list) else []
                if old_items:
                    rel_lists[i] = old_items
                    new_related[s['videoId']] = {'t': now, 'items': old_items}
                    continue
            rel_lists[i] = items
            new_related[s['videoId']] = {'t': now, 'items': items}
        for (i, pair), items in zip(fetch_queries, fsearch):
            items = items if isinstance(items, list) else []
            if not items:
                old = cached_search.get(pair[0])
                old_items = old.get('items') if old and isinstance(old.get('items'), list) else []
                if old_items:
                    search_lists[i] = old_items
                    new_search[pair[0]] = {'t': now, 'items': old_items}
                    continue
            search_lists[i] = items
            new_search[pair[0]] = {'t': now, 'items': items}
        save_link_cache(state_dir, new_related, new_search)
    else:
        save_link_cache(state_dir, new_related, new_search)
    if not rss_saved:
        store_rss_results({})

    _finalize_channel_categories(model, rss_cache, now)
    scores, evidence = _compute_topic_scores(model)
    candidate_topics = [tid for tid in _pick_topics(scores, evidence, limit=9)
                        if tid not in blocked_topic_cats]
    top_score = max(scores.values(), default=0.0)
    interest_norm = ({tid: sc / top_score for tid, sc in scores.items()} if top_score > 0 else {})
    seeds = plan_seeds
    rel_lists = [x if isinstance(x, list) else [] for x in rel_lists]
    search_lists = [x if isinstance(x, list) else [] for x in search_lists]
    seeds_with_lists = list(zip(seeds, rel_lists))
    search_with_lists = list(zip(search_queries, search_lists))
    candidates = _collect_candidates(model, rss_cache, seeds_with_lists, search_with_lists, now, interest_norm)
    if blocked_ids or blocked_names or blocked_topics:
        for vid in list(candidates.keys()):
            c = candidates[vid]
            cid = c.get('channelId') or ''
            cname = _canon_channel(c.get('channel') or '')
            if ((cid and cid in blocked_ids) or (cname and cname in blocked_names) or
                    (blocked_topics and _blocked_topic_matches_candidate(c, blocked_topics, blocked_topic_cats))):
                del candidates[vid]

    meta_cache = load_video_meta_cache(state_dir)
    meta_dirty = False
    for c in candidates.values():
        c['is_short'] = title_marks_short(c.get('title'))
        m = meta_cache.get(c['videoId'])
        if m and now - int(m.get('t') or 0) <= META_CACHE_TTL_SEC:
            c['meta_cached'] = True
            if m.get('d') and not c.get('duration'):
                c['duration'] = m['d']
            if m.get('s'):
                c['is_short'] = True

    def select_home_feeds():
        eligible = [c for c in candidates.values() if not c.get('is_short')]
        all_cands = sorted(eligible,
                           key=lambda c: (-c['base_score'], c['age_days'], -c.get('epoch', 0), c['videoId']))
        fy = _select_for_you(all_cands, 60, ch_cap_first=2, cat_frac=0.32, ch_cap_second=3)
        touts = []
        for tid in candidate_topics:
            if len(touts) >= 7:
                break
            threshold = 0.30
            pool = []
            while True:
                pool = [c for c in eligible if c['cats_rel'].get(tid, 0.0) >= threshold]
                if len(pool) >= 6 or threshold <= 0.12:
                    break
                threshold *= 0.6
            if len(pool) < 3:
                continue
            scored = []
            for c in pool:
                rel = c['cats_rel'].get(tid, 0.0)
                sc = c['base_score'] + 2.8 * min(1.5, rel) + 0.9 * interest_norm.get(tid, 0.0)
                scored.append((sc, c))
            scored.sort(key=lambda x: (-x[0], x[1]['age_days'], -x[1].get('epoch', 0), x[1]['videoId']))
            picked = _select_recent_tiered([x[1] for x in scored], 40, ch_cap_first=2, ch_cap_second=3,
                                           min_primary=6)
            if len(picked) >= 3:
                touts.append({'id': tid, 'name': _TOPIC_NAMES.get(tid, tid), 'items': picked})
        return fy, touts

    foryou = []
    topic_outputs = []
    attempted_meta = set()
    for _attempt in range(12):
        foryou, topic_outputs = select_home_feeds()
        selected = {}
        for c in foryou:
            selected[c['videoId']] = c
        for t in topic_outputs:
            for c in t['items']:
                selected.setdefault(c['videoId'], c)
        need = [vid for vid, c in selected.items()
                if not c.get('is_short') and not c.get('meta_cached') and vid not in attempted_meta]
        if not need:
            break
        fetched = fetch_video_meta_many(need, workers=32)
        found_short = False
        for vid in need:
            attempted_meta.add(vid)
            c = candidates.get(vid)
            if not c:
                continue
            m = fetched.get(vid) or {}
            duration = clean_field(m.get('duration') or '', 20)
            if duration and not c.get('duration'):
                c['duration'] = duration
            if 'is_short' in m:
                c['meta_cached'] = True
                short = bool(m['is_short'])
                meta_cache[vid] = {'t': now, 'd': duration or c.get('duration', ''), 's': 1 if short else 0}
                meta_dirty = True
                if short:
                    c['is_short'] = True
                    found_short = True
        if meta_dirty:
            # Persist each batch so a manual refresh superseding this build keeps the progress.
            save_video_meta_cache(state_dir, meta_cache)
            meta_dirty = False
        if not found_short:
            break
    if meta_dirty:
        save_video_meta_cache(state_dir, meta_cache)

    def feed_line(c):
        return '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' % (
            c['videoId'], clean_field(c.get('title', ''), 300), clean_field(c.get('channel', ''), 200),
            clean_field(c.get('channelId', ''), 40), clean_field(c.get('duration', ''), 20),
            clean_field(c.get('views', ''), 60), clean_field(c.get('published', ''), 80))

    out_path = os.path.join(state_dir, 'recommended.tsv')
    tmp = out_path + '.tmp'
    with open(tmp, 'w', encoding='utf-8', newline='\n') as f:
        f.write('# built=%d subs=%d history=%d related_seeds=%d channels=%d topics=%d format=%d\n' % (
            now, len(subs), len(hist), len(seeds), len(feed_cids), len(topic_outputs), HOME_FEED_FORMAT))
        for c in foryou:
            f.write(feed_line(c))
    os.replace(tmp, out_path)

    topics_path = os.path.join(state_dir, 'home_topics.tsv')
    ttmp = topics_path + '.tmp'
    with open(ttmp, 'w', encoding='utf-8', newline='\n') as f:
        f.write('# built=%d topics=%d format=%d\n' % (now, len(topic_outputs), HOME_FEED_FORMAT))
        for t in topic_outputs:
            f.write('#topic\t%s\t%s\n' % (clean_field(t['id'], 32), clean_field(t['name'], 60)))
            for c in t['items']:
                f.write(feed_line(c))
    os.replace(ttmp, topics_path)

    sub_res = {'items': 0, 'channels': 0}
    try:
        sub_res = build_subscription_feed(state_dir, subs, hist, local, rss_cache)
        if sub_res.get('durations'):
            for cid in rss_order:
                rec = cached.get(cid)
                items = rss_cache.get(cid)
                if not isinstance(rec, dict) or not isinstance(items, list):
                    continue
                durs = {e.get('videoId'): e.get('duration') for e in items
                        if isinstance(e, dict) and e.get('duration')}
                for e in (rec.get('items') or []):
                    if isinstance(e, dict) and not e.get('duration') and e.get('videoId') in durs:
                        e['duration'] = durs[e['videoId']]
            save_rss_cache(state_dir, {cid: cached[cid] for cid in rss_order if cid in cached})
    except Exception as e:
        print('subscription feed build failed: %s' % e, file=sys.stderr)
    return {'subs': len(subs), 'history': len(hist), 'related_seeds': len(seeds),
            'channels': len(feed_cids), 'items': len(foryou), 'topics': len(topic_outputs),
            'subfeed_items': sub_res.get('items', 0), 'subfeed_channels': sub_res.get('channels', 0)}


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
        print('usage: import_tool.py server <stateDir> <statusFile> [parentPid] | recommend <stateDir> [--account] [--refresh] | kids <stateDir> <request.json> <out.tsv> | parse <file> <outDir>', file=sys.stderr)
        return 2
    mode = args[0]
    if mode == 'server' and len(args) >= 3:
        parent = int(args[3]) if len(args) > 3 and args[3].isdigit() else 0
        return run_server(args[1], args[2], parent)
    if mode == 'recommend' and len(args) >= 2:
        state_dir = args[1]
        try:
            res = build_recommendations(state_dir, include_account=('--account' in args[2:]),
                                        force_refresh=('--refresh' in args[2:]))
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
