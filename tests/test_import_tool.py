#!/usr/bin/env python3
"""Host tests for the local Home recommendation builder (packaging/import_tool.py)."""
import json
import os
import shutil
import sys
import tempfile
import time
import unittest
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'packaging'))
import import_tool as T  # noqa: E402


def cid(n):
    return 'UC' + ('%022d' % n)


def vid(n):
    return 'v%010d' % n


def candidate(video_id, channel_id, watched, age_days, score, cat='gaming'):
    return {
        'videoId': video_id,
        'title': video_id,
        'channel': channel_id,
        'channelId': channel_id,
        'watched_channel': watched,
        'age_days': age_days,
        'base_score': score,
        'primary_cat': cat,
        'cats_rel': {cat: 1.0},
    }


class ForYouTierTests(unittest.TestCase):
    def test_watched_latest_then_older_then_unseen(self):
        items = []
        for i in range(20):
            items.append(candidate(vid(100 + i), cid(20 + i), True, 1.0 + i * 0.1, 50.0 - i))
        for i in range(5):
            items.append(candidate(vid(200 + i), cid(60 + i), True, 10.0 + i, 40.0 - i))
        for i in range(10):
            items.append(candidate(vid(300 + i), cid(80 + i), False, 0.2, 200.0 - i))
        items.sort(key=lambda c: -c['base_score'])
        picked = T._select_for_you(items, 10, ch_cap_first=2, cat_frac=0.32, ch_cap_second=3)
        self.assertEqual(len(picked), 10)
        buckets = [('fresh' if c['watched_channel'] and c['age_days'] <= T.HOME_IDEAL_AGE_DAYS
                    else 'older' if c['watched_channel'] else 'similar') for c in picked]
        self.assertEqual(buckets[:6], ['fresh'] * 6)
        self.assertEqual(buckets[6:8], ['older'] * 2)
        self.assertEqual(buckets[8:], ['similar'] * 2)
        self.assertNotIn(False, [c['watched_channel'] for c in picked[:8]])

    def test_high_scoring_unseen_never_precedes_watched(self):
        items = [
            candidate(vid(1), cid(1), True, 2.0, 1.0),
            candidate(vid(2), cid(2), True, 9.0, 1.0),
        ]
        for i in range(15):
            items.append(candidate(vid(10 + i), cid(10 + i), False, 0.1, 999.0 - i))
        items.sort(key=lambda c: -c['base_score'])
        picked = T._select_for_you(items, 8, ch_cap_first=2, cat_frac=0.32, ch_cap_second=3)
        self.assertEqual([c['videoId'] for c in picked[:2]], [vid(1), vid(2)])
        self.assertTrue(all(not c['watched_channel'] for c in picked[2:]))

    def test_watched_only_feed_fills_from_similar_after_watched(self):
        items = [candidate(vid(1), cid(1), True, 1.0, 1.0)]
        for i in range(10):
            items.append(candidate(vid(10 + i), cid(10 + i), False, 1.0, 50.0 - i))
        items.sort(key=lambda c: -c['base_score'])
        picked = T._select_for_you(items, 6)
        self.assertEqual(picked[0]['videoId'], vid(1))
        self.assertTrue(all(not c['watched_channel'] for c in picked[1:]))
        self.assertEqual(len(picked), 6)


class RecommendationRefreshTests(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix='bt-import-test-')
        self.now = int(time.time())
        self.channels = [
            (cid(1), 'Alpha Gaming', 'gaming'),
            (cid(2), 'Beta Gaming', 'gaming'),
            (cid(3), 'Gamma Music', 'music'),
            (cid(4), 'Delta Tech', 'tech'),
            (cid(5), 'Echo Music', 'music'),
        ]
        self.rss = {}
        self.related = []
        self.searches = []
        self.calls = {'rss': [], 'related': [], 'search': [], 'meta': []}
        self.meta_short = set()
        self._make_state()

    def tearDown(self):
        shutil.rmtree(self.dir, ignore_errors=True)

    def _title(self, kind, n, fresh=True):
        prefix = 'NEW ' if fresh == 'new' else ''
        if kind == 'gaming':
            return '%sMinecraft gameplay episode %d' % (prefix, n)
        if kind == 'music':
            return '%sOfficial music video song %d' % (prefix, n)
        return '%sTech smartphone review %d' % (prefix, n)

    def _entry(self, vnum, ch_idx, kind, age_hours, fresh=True):
        c_id, c_name, _ = self.channels[ch_idx]
        ep = self.now - int(age_hours * 3600)
        return {
            'videoId': vid(vnum), 'title': self._title(kind, vnum, fresh),
            'channel': c_name, 'channelId': c_id, 'duration': '10:00',
            'views': '1K views', 'published': '1 hour ago', 'epoch': ep,
        }

    def _write_tsv(self, name, lines):
        with open(os.path.join(self.dir, name), 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(lines) + '\n')

    def _make_state(self):
        subs = []
        for c_id, c_name, _ in self.channels[:4]:
            subs.append('%s\t%s\thttps://www.youtube.com/channel/%s' % (c_id, c_name, c_id))
        self._write_tsv('imported_subs.tsv', ['# test subs'] + subs)
        hist = []
        for i in range(30):
            ch_idx = i % 5
            c_id, c_name, kind = self.channels[ch_idx]
            hist.append('%s\t%d\t%s\t%s\t%s' % (
                vid(5000 + i), self.now - i * 3600 - 60, self._title(kind, i), c_name, c_id))
        self._write_tsv('imported_history.tsv', ['# test history'] + hist)
        for idx, (c_id, _name, kind) in enumerate(self.channels):
            entries = []
            for j in range(9):
                entries.append(self._entry(idx * 100 + 10 + j, idx, kind, 1 + j))
            for j in range(3):
                entries.append(self._entry(idx * 100 + 50 + j, idx, kind, 24 * (10 + j)))
            self.rss[c_id] = entries
        # Unseen-channel search/related candidates with very high base relevance.
        self.related = [{
            'videoId': vid(700), 'title': self._title('gaming', 700),
            'channel': 'Unseen Gaming', 'channelId': cid(90),
            'duration': '10:00', 'views': '2K views', 'published': '1 hour ago',
        }]
        self.searches = [{
            'videoId': vid(701), 'title': self._title('music', 701),
            'channel': 'Unseen Music', 'channelId': cid(91),
            'duration': '10:00', 'views': '2K views', 'published': '1 hour ago',
        }]

    def _fetch_rss(self, channel_id):
        self.calls['rss'].append(channel_id)
        return [dict(e) for e in self.rss.get(channel_id, [])]

    def _fetch_related(self, video_id):
        self.calls['related'].append(video_id)
        return [dict(e) for e in self.related]

    def _fetch_search(self, query, params=''):
        self.calls['search'].append(query)
        return [dict(e) for e in self.searches]

    def _fetch_meta(self, video_id):
        self.calls['meta'].append(video_id)
        return {'duration': '10:00', 'is_short': video_id in self.meta_short}

    def _run_build(self, force_refresh=False):
        with mock.patch.object(T, 'fetch_rss', side_effect=self._fetch_rss), \
             mock.patch.object(T, 'fetch_related', side_effect=self._fetch_related), \
             mock.patch.object(T, 'fetch_search', side_effect=self._fetch_search), \
             mock.patch.object(T, 'fetch_video_meta', side_effect=self._fetch_meta), \
             mock.patch.object(T, 'fetch_video_duration', return_value=''):
            return T.build_recommendations(self.dir, force_refresh=force_refresh)

    def _read_items(self, path):
        out = []
        with open(os.path.join(self.dir, path), encoding='utf-8') as f:
            for line in f:
                line = line.rstrip('\n')
                if not line or line.startswith('#'):
                    continue
                out.append(line.split('\t'))
        return out

    def _read_topics(self):
        topics = {}
        cur = None
        with open(os.path.join(self.dir, 'home_topics.tsv'), encoding='utf-8') as f:
            for line in f:
                line = line.rstrip('\n')
                if line.startswith('#topic\t'):
                    parts = line.split('\t')
                    cur = parts[1]
                    topics[cur] = []
                elif line and not line.startswith('#') and cur:
                    topics[cur].append(line.split('\t'))
        return topics

    def test_force_refresh_fetches_fresh_data_for_for_you_and_all_topics(self):
        first = self._run_build(force_refresh=False)
        self.assertGreater(first['items'], 0)
        self.assertGreater(first['topics'], 0)
        recs = self._read_items('recommended.tsv')
        self.assertEqual(len(recs), 60)
        self.assertNotIn(vid(700), [r[0] for r in recs[:10]])

        # Normal builds reuse fresh caches: no network/metadata calls and the new upload is absent.
        self.calls = {'rss': [], 'related': [], 'search': [], 'meta': []}
        rss2 = {c: [dict(e) for e in entries] for c, entries in self.rss.items()}
        rss2[cid(1)].insert(0, self._entry(900, 0, 'gaming', 0.1, fresh='new'))
        rss2[cid(3)].insert(0, self._entry(901, 2, 'music', 0.1, fresh='new'))
        self.rss = rss2
        self._run_build(force_refresh=False)
        self.assertEqual(self.calls, {'rss': [], 'related': [], 'search': [], 'meta': []})
        ids = {r[0] for r in self._read_items('recommended.tsv')}
        self.assertNotIn(vid(900), ids)
        self.assertNotIn(vid(901), ids)

        # A manual refresh bypasses rss + related/search caches and updates every topic tab.
        self.related = [{
            'videoId': vid(702), 'title': self._title('gaming', 702),
            'channel': 'Fresh Related', 'channelId': cid(92),
            'duration': '10:00', 'views': '2K views', 'published': '1 hour ago',
        }]
        self.searches = [{
            'videoId': vid(703), 'title': self._title('music', 703),
            'channel': 'Fresh Search', 'channelId': cid(93),
            'duration': '10:00', 'views': '2K views', 'published': '1 hour ago',
        }]
        self.calls = {'rss': [], 'related': [], 'search': [], 'meta': []}
        self._run_build(force_refresh=True)
        self.assertEqual(set(self.calls['rss']), {c[0] for c in self.channels})
        self.assertTrue(self.calls['related'])
        self.assertTrue(self.calls['search'])

        recs = self._read_items('recommended.tsv')
        rec_ids = [r[0] for r in recs]
        self.assertIn(vid(900), rec_ids[:10])
        self.assertIn(vid(901), rec_ids[:10])
        self.assertIn(vid(702), rec_ids)
        self.assertIn(vid(703), rec_ids)

        topics = self._read_topics()
        self.assertIn('gaming', topics)
        self.assertIn('music', topics)
        gaming_ids = [r[0] for r in topics['gaming']]
        music_ids = [r[0] for r in topics['music']]
        self.assertIn(vid(900), gaming_ids)
        self.assertIn(vid(901), music_ids)
        self.assertIn(vid(702), gaming_ids)
        self.assertIn(vid(703), music_ids)

    def test_imported_for_you_watched_channels_beat_unseen_sources(self):
        self._run_build(force_refresh=False)
        recs = self._read_items('recommended.tsv')
        watched_channels = {c[0] for c in self.channels}
        self.assertEqual(len(recs), 60)
        # The top of For You is watched/subscribed channels; unseen channels only in the tail.
        self.assertTrue(all(r[3] in watched_channels for r in recs[:40]))
        self.assertIn(cid(90), {r[3] for r in recs[45:]})
        self.assertNotIn(cid(90), {r[3] for r in recs[:40]})
        with open(os.path.join(self.dir, 'recommended.tsv'), encoding='utf-8') as f:
            self.assertIn('format=2', f.readline())
        with open(os.path.join(self.dir, 'home_topics.tsv'), encoding='utf-8') as f:
            self.assertIn('format=2', f.readline())

    def test_blocked_channels_excluded_from_home_and_subscription_feeds(self):
        self._run_build(force_refresh=False)
        blocked = {cid(1), cid(90)}
        with open(os.path.join(self.dir, 'blocked_channels.tsv'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# BananaTube blocked channels\n')
            for i, c in enumerate(sorted(blocked)):
                f.write('%s\tBlocked %d\n' % (c, i))
        self._run_build(force_refresh=True)
        recs = self._read_items('recommended.tsv')
        self.assertGreater(len(recs), 0)
        self.assertNotIn(cid(1), {r[3] for r in recs})
        self.assertNotIn(cid(90), {r[3] for r in recs})
        self.assertNotIn(vid(700), {r[0] for r in recs})
        topics = self._read_topics()
        topic_ids = {r[0] for items in topics.values() for r in items}
        topic_cids = {r[3] for items in topics.values() for r in items}
        self.assertNotIn(cid(1), topic_cids)
        self.assertNotIn(cid(90), topic_cids)
        self.assertNotIn(vid(700), topic_ids)
        subfeed = self._read_items('subscription_feed.tsv')
        self.assertGreater(len(subfeed), 0)
        self.assertNotIn(cid(1), {r[3] for r in subfeed})
        self.assertTrue(any(r[3] in {cid(2), cid(3), cid(4)} for r in subfeed))

    def test_blocked_topics_excluded_from_home_and_subscription_feeds(self):
        self._run_build(force_refresh=False)
        with open(os.path.join(self.dir, 'blocked_topics.tsv'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# BananaTube blocked topics\nMinecraft\n')
        self._run_build(force_refresh=True)
        recs = self._read_items('recommended.tsv')
        self.assertGreater(len(recs), 0)
        self.assertTrue(all('minecraft' not in r[1].lower() for r in recs))
        self.assertNotIn(vid(700), {r[0] for r in recs})
        topics = self._read_topics()
        self.assertNotIn('gaming', topics)  # fully blocked by the blocked topic metadata/category.
        self.assertIn('music', topics)
        all_topic_rows = [r for items in topics.values() for r in items]
        self.assertTrue(all('minecraft' not in r[1].lower() for r in all_topic_rows))
        subfeed = self._read_items('subscription_feed.tsv')
        self.assertGreater(len(subfeed), 0)
        self.assertTrue(all('minecraft' not in r[1].lower() for r in subfeed))
        self.assertTrue(any(r[3] in {cid(3), cid(4), cid(5)} for r in subfeed))

        # Blocking a topic that matches a category name removes that whole category tab.
        with open(os.path.join(self.dir, 'blocked_topics.tsv'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# BananaTube blocked topics\nmusic\n')
        self._run_build(force_refresh=True)
        topics = self._read_topics()
        self.assertNotIn('music', topics)
        recs = self._read_items('recommended.tsv')
        self.assertTrue(all('music' not in r[1].lower() for r in recs))
        self.assertTrue(all('music' not in r[1].lower() for r in self._read_items('subscription_feed.tsv')))

    def test_blocked_topic_channel_name_is_excluded(self):
        self._run_build(force_refresh=False)
        with open(os.path.join(self.dir, 'blocked_topics.tsv'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('# BananaTube blocked topics\nalpha\n')
        self._run_build(force_refresh=True)
        recs = self._read_items('recommended.tsv')
        self.assertTrue(all(r[3] != cid(1) for r in recs))
        self.assertTrue(all('Alpha Gaming' not in r[2] for r in recs))
        subfeed = self._read_items('subscription_feed.tsv')
        self.assertTrue(all(r[3] != cid(1) for r in subfeed))
        topics = self._read_topics()
        self.assertIn('gaming', topics)
        self.assertNotIn(cid(1), {r[3] for items in topics.values() for r in items})

    def test_blocked_topic_matching_rules(self):
        minecraft = [T._blocked_topic_tokens('Minecraft')]
        self.assertTrue(T._blocked_topic_matches_text("EPIC MINECRAFT!!!", minecraft))
        cooking = [T._blocked_topic_tokens('cooking')]
        self.assertTrue(T._blocked_topic_matches_text('Cook with butter', cooking))
        call = [T._blocked_topic_tokens('Call of Duty')]
        self.assertTrue(T._blocked_topic_matches_text('Best Call-of-Duty moments', call))
        self.assertFalse(T._blocked_topic_matches_text('A call about beauty', call))
        cat = [T._blocked_topic_tokens('cat')]
        self.assertFalse(T._blocked_topic_matches_text('Education video', cat))
        self.assertTrue(T._blocked_topic_matches_text('A CAT video', cat))
        self.assertEqual(T._blocked_topic_category_ids([T._blocked_topic_tokens('gaming')]), {'gaming'})
        self.assertIn('movies_tv', T._blocked_topic_category_ids([T._blocked_topic_tokens('movies')]))

    def test_shorts_excluded_from_home_feeds_but_search_data_unchanged(self):
        # Shorts are filtered only from the Home outputs; related/search source lists stay as fetched.
        # A watched-channel RSS short (canonical /shorts/), a #shorts title, and a related short.
        self.meta_short.add(vid(10))
        self.meta_short.add(vid(700))
        for e in self.rss[cid(1)]:
            if e['videoId'] == vid(11):
                e['title'] = 'Minecraft quick clip #shorts'
        result = self._run_build(force_refresh=False)
        self.assertGreater(result['items'], 0)
        self.assertTrue(self.calls['related'])  # related/search fetching itself is unchanged
        self.assertTrue(self.calls['search'])
        recs = self._read_items('recommended.tsv')
        rec_ids = {r[0] for r in recs}
        self.assertNotIn(vid(10), rec_ids)
        self.assertNotIn(vid(11), rec_ids)
        self.assertNotIn(vid(700), rec_ids)
        self.assertGreaterEqual(len(recs), 55)
        self.assertIn(vid(701), rec_ids)
        topics = self._read_topics()
        all_topic_ids = {r[0] for items in topics.values() for r in items}
        self.assertNotIn(vid(10), all_topic_ids)
        self.assertNotIn(vid(11), all_topic_ids)
        self.assertNotIn(vid(700), all_topic_ids)
        # Shorts metadata is persisted for future builds; normal search candidates remain fetchable.
        meta_path = os.path.join(self.dir, 'video_meta_cache.json')
        self.assertTrue(os.path.exists(meta_path))
        with open(meta_path, encoding='utf-8') as f:
            meta = json.load(f)['videos']
        self.assertEqual(meta[vid(10)]['s'], 1)
        self.assertEqual(meta[vid(700)]['s'], 1)
        # A fresh search result that is a Short is filtered on the next fresh refresh too.
        self.searches.append({
            'videoId': vid(704), 'title': self._title('music', 704),
            'channel': 'Short Search', 'channelId': cid(94),
            'duration': '10:00', 'views': '2K views', 'published': '1 hour ago',
        })
        self.meta_short.add(vid(704))
        self._run_build(force_refresh=True)
        rec_ids = {r[0] for r in self._read_items('recommended.tsv')}
        self.assertNotIn(vid(704), rec_ids)
        self.assertNotIn(vid(10), rec_ids)
        self.assertNotIn(vid(700), rec_ids)
        self.assertIn(vid(701), rec_ids)


class VideoMetaTests(unittest.TestCase):
    def setUp(self):
        T._PLAYER_META_BLOCKED.clear()

    def tearDown(self):
        T._PLAYER_META_BLOCKED.clear()

    def test_oembed_detects_short_and_skips_bot_gated_player(self):
        oembed = json.dumps({'width': 113, 'height': 200})
        with mock.patch.object(T, 'get_text', return_value=oembed), \
             mock.patch.object(T, 'post_json', return_value={'playabilityStatus': {'status': 'LOGIN_REQUIRED'}}) as post:
            meta = T.fetch_video_meta('5FrtantXpmM')
        self.assertTrue(meta['is_short'])
        self.assertTrue(T._PLAYER_META_BLOCKED.is_set())
        self.assertEqual(post.call_count, 1)
        with mock.patch.object(T, 'get_text', return_value=json.dumps({'width': 200, 'height': 113})), \
             mock.patch.object(T, 'post_json') as post2:
            meta2 = T.fetch_video_meta('X4aR10E5akY')
        self.assertFalse(meta2['is_short'])
        self.assertEqual(post2.call_count, 0)


if __name__ == '__main__':
    unittest.main(verbosity=2)
