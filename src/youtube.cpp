// BananaTube Phase 5 - YouTube InnerTube metadata service.
// Original implementation using the public, unauthenticated WEB InnerTube endpoints (no account, no cookies).
#include "youtube.h"
#include "auth.h"
#include "common.h"
#include "json_min.h"
#include <curl/curl.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <unistd.h>

namespace {

constexpr const char* CLIENT_VERSION = "2.20261215.00.00";
constexpr const char* CHANNEL_VIDEOS_PARAMS = "EgZ2aWRlb3PyBgQKAjoA";
constexpr size_t MAX_RESPONSE = 4 * 1024 * 1024;
constexpr size_t MAX_ITEMS = 60;

const char* const UA = "Mozilla/5.0 (X11; Linux aarch64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/124.0 Safari/537.36";
constexpr const char* TV_CLIENT_VERSION = "7.20260707.07.00";
constexpr const char* TV_UA =
	"Mozilla/5.0 (ChromiumStylePlatform) Cobalt/25.lts.30.1034943-gold (unlike Gecko), Unknown_TV_Unknown_0/Unknown (Unknown, Unknown)";

std::string jsonEscape(const std::string& s)
{
	std::string o;
	o.reserve(s.size() + 8);
	for (unsigned char c : s)
	{
		switch (c)
		{
		case '"': o += "\\\""; break;
		case '\\': o += "\\\\"; break;
		case '\n': o += "\\n"; break;
		case '\r': o += "\\r"; break;
		case '\t': o += "\\t"; break;
		default:
			if (c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
			else o += (char)c;
		}
	}
	return o;
}

std::string contextJson()
{
	return std::string("\"context\":{\"client\":{\"clientName\":\"WEB\",\"clientVersion\":\"") + CLIENT_VERSION +
	       "\",\"hl\":\"en\",\"gl\":\"US\"}}";
}

const JsonValue* findKey(const JsonValue& v, const char* key, int depth = 0)
{
	if (depth > 40) return nullptr;
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* x = v.get(key)) return x;
		for (const auto& kv : v.obj)
		{
			if (const JsonValue* r = findKey(kv.second, key, depth + 1)) return r;
		}
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr)
			if (const JsonValue* r = findKey(x, key, depth + 1)) return r;
	}
	return nullptr;
}

std::string browseIdFrom(const JsonValue* v)
{
	if (!v) return "";
	const JsonValue* b = findKey(*v, "browseId");
	if (b && b->type == JsonValue::String && b->str.size() >= 10 && b->str.compare(0, 2, "UC") == 0) return b->str;
	return "";
}

// Text in classic (simpleText/runs) and newer (content/dynamicTextViewModel) renderers.
std::string jtext(const JsonValue* v, int depth = 0)
{
	if (!v || depth > 8) return "";
	if (v->type == JsonValue::String) return v->str;
	if (v->type != JsonValue::Object) return "";
	if (const std::string* s = v->getStr("simpleText")) return *s;
	if (const std::string* s = v->getStr("content")) return *s;
	if (const JsonValue* runs = v->get("runs"))
	{
		if (runs->type == JsonValue::Array)
		{
			std::string o;
			for (const auto& r : runs->arr)
				if (const std::string* t = r.getStr("text")) o += *t;
			if (!o.empty()) return o;
		}
	}
	for (const char* k : {"dynamicTextViewModel", "text", "title", "metadataText"})
	{
		if (const JsonValue* x = v->get(k))
		{
			std::string r = jtext(x, depth + 1);
			if (!r.empty()) return r;
		}
	}
	return "";
}

bool validVideoId(const std::string& id)
{
	return btValidVideoId(id);
}

bool validDurationText(const std::string& s)
{
	if (s.empty() || s.size() > 12) return false;
	bool digit = false, colon = false;
	for (char c : s)
	{
		if (isdigit((unsigned char)c)) digit = true;
		else if (c == ':') colon = true;
		else return false;
	}
	return digit && colon;
}

std::string badgeDuration(const JsonValue& v)
{
	if (v.type == JsonValue::Object)
	{
		if (const JsonValue* b = v.get("thumbnailBadgeViewModel"))
		{
			std::string t = jtext(b->get("text"));
			if (validDurationText(t)) return t;
		}
		for (const auto& kv : v.obj)
		{
			std::string r = badgeDuration(kv.second);
			if (!r.empty()) return r;
		}
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr)
		{
			std::string r = badgeDuration(x);
			if (!r.empty()) return r;
		}
	}
	return "";
}

std::string continuationToken(const JsonValue& root)
{
	std::string commandToken, nextToken;
	std::function<void(const JsonValue&, int)> walk = [&](const JsonValue& v, int depth) {
		if ((!commandToken.empty() && !nextToken.empty()) || depth > 40) return;
		if (v.type == JsonValue::Object)
		{
			if (const JsonValue* cc = v.get("continuationCommand"))
			{
				if (const JsonValue* t = cc->get("token"))
				{
					if (commandToken.empty() && t->type == JsonValue::String && !t->str.empty()) commandToken = t->str;
				}
			}
			// TVHTML5 browse continuations use nextContinuationData.continuation (never reloadContinuationData).
			if (const JsonValue* ncd = v.get("nextContinuationData"))
			{
				if (const JsonValue* t = ncd->get("continuation"))
				{
					if (nextToken.empty() && t->type == JsonValue::String && !t->str.empty()) nextToken = t->str;
				}
			}
			for (const auto& kv : v.obj)
			{
				walk(kv.second, depth + 1);
				if (!commandToken.empty() && !nextToken.empty()) return;
			}
		}
		else if (v.type == JsonValue::Array)
		{
			for (const auto& x : v.arr)
			{
				walk(x, depth + 1);
				if (!commandToken.empty() && !nextToken.empty()) return;
			}
		}
	};
	walk(root, 0);
	return !commandToken.empty() ? commandToken : nextToken;
}

std::string firstSubscriberText(const JsonValue& v, int depth = 0)
{
	if (depth > 40) return "";
	if (v.type == JsonValue::String)
	{
		const std::string& s = v.str;
		if (s.size() <= 40 && s.find("subscriber") != std::string::npos) return s;
		return "";
	}
	if (v.type == JsonValue::Object)
	{
		for (const auto& kv : v.obj)
		{
			std::string r = firstSubscriberText(kv.second, depth + 1);
			if (!r.empty()) return r;
		}
	}
	else if (v.type == JsonValue::Array)
	{
		for (const auto& x : v.arr)
		{
			std::string r = firstSubscriberText(x, depth + 1);
			if (!r.empty()) return r;
		}
	}
	return "";
}

std::string thumbnailFromClassic(const JsonValue* thumb)
{
	if (!thumb || thumb->type != JsonValue::Object) return "";
	const JsonValue* arr = thumb->get("thumbnails");
	if (!arr || arr->type != JsonValue::Array || arr->arr.empty()) return "";
	std::string best;
	for (const auto& t : arr->arr)
		if (const std::string* u = t.getStr("url")) best = *u;
	return best;
}

bool parseClassicVideo(const JsonValue& vr, YtItem& it)
{
	if (const std::string* id = vr.getStr("videoId")) it.videoId = *id;
	if (!validVideoId(it.videoId)) return false;
	it.isChannel = false;
	it.title = jtext(vr.get("title"));
	if (it.title.empty())
	{
		if (const std::string* t = vr.getStr("title")) it.title = *t;
	}
	it.duration = jtext(vr.get("lengthText"));
	it.views = jtext(vr.get("shortViewCountText"));
	if (it.views.empty()) it.views = jtext(vr.get("viewCountText"));
	it.published = jtext(vr.get("publishedTimeText"));
	const JsonValue* by = vr.get("ownerText");
	if (!by) by = vr.get("shortBylineText");
	it.channel = jtext(by);
	it.channelId = browseIdFrom(by);
	if (it.channelId.empty()) it.channelId = browseIdFrom(vr.get("navigationEndpoint"));
	if (it.title.empty()) it.title = it.videoId;
	return true;
}

bool parseLockup(const JsonValue& lv, YtItem& it)
{
	const std::string* ct = lv.getStr("contentType");
	if (ct && *ct != "LOCKUP_CONTENT_TYPE_VIDEO") return false; // skip shorts/playlists/mixes in video lists
	const std::string* id = lv.getStr("contentId");
	if (!id) return false;
	it.videoId = *id;
	if (!validVideoId(it.videoId)) return false;
	it.isChannel = false;
	const JsonValue* meta = lv.get("metadata");
	const JsonValue* lmm = meta ? meta->get("lockupMetadataViewModel") : nullptr;
	if (lmm)
	{
		it.title = jtext(lmm->get("title"));
		if (const JsonValue* m = lmm->get("metadata"))
		{
			if (const JsonValue* cm = m->get("contentMetadataViewModel"))
			{
				if (const JsonValue* rows = cm->get("metadataRows"))
				{
					if (rows->type == JsonValue::Array)
					{
						for (size_t r = 0; r < rows->arr.size() && r < 3; r++)
						{
							const JsonValue* parts = rows->arr[r].get("metadataParts");
							if (!parts || parts->type != JsonValue::Array) continue;
							std::string first, second;
							for (const auto& p : parts->arr)
							{
								std::string t = jtext(p.get("text"));
								if (first.empty()) first = t; else if (second.empty()) second = t;
							}
							if (r == 0 && !first.empty()) it.channel = first;
							else if (r == 1)
							{
								it.views = first;
								it.published = second;
							}
						}
					}
				}
			}
		}
	}
	if (it.title.empty()) it.title = it.videoId;
	it.channelId = browseIdFrom(meta);
	if (it.channelId.empty()) it.channelId = browseIdFrom(&lv);
	it.duration = badgeDuration(lv);
	return true;
}

bool parseChannelRenderer(const JsonValue& cr, YtItem& it)
{
	const std::string* id = cr.getStr("channelId");
	if (!id || id->size() < 10 || id->compare(0, 2, "UC") != 0) return false;
	it = YtItem{};
	it.isChannel = true;
	it.channelId = *id;
	it.title = jtext(cr.get("title"));
	it.channel = it.title;
	it.subscribers = jtext(cr.get("subscriberCountText"));
	if (it.subscribers.empty()) it.subscribers = jtext(cr.get("videoCountText"));
	it.description = jtext(cr.get("descriptionSnippet"));
	if (it.title.empty()) it.title = it.channelId;
	return true;
}

// Shorts lockups (search/related shelves) are parsed only when Hide Shorts is turned off in Settings.
bool parseShortsLockup(const JsonValue& sl, YtItem& it)
{
	it = YtItem{};
	std::string id;
	if (const JsonValue* tap = sl.get("onTap"))
	{
		if (const JsonValue* ic = tap->get("innertubeCommand"))
		{
			if (const JsonValue* reel = ic->get("reelWatchEndpoint"))
			{
				if (const std::string* v = reel->getStr("videoId")) id = *v;
			}
			if (id.empty())
			{
				if (const JsonValue* cm = ic->get("commandMetadata"))
				{
					if (const JsonValue* wm = cm->get("webCommandMetadata"))
					{
						if (const std::string* u = wm->getStr("url"))
						{
							size_t p = u->rfind("/shorts/");
							if (p != std::string::npos) id = u->substr(p + 8, 11);
						}
					}
				}
			}
		}
	}
	if (id.empty())
	{
		if (const std::string* ent = sl.getStr("entityId"))
		{
			static const std::string prefix = "shorts-shelf-item-";
			if (ent->compare(0, prefix.size(), prefix) == 0) id = ent->substr(prefix.size());
		}
	}
	if (!validVideoId(id)) return false;
	it.videoId = id;
	it.isShort = true;
	if (const JsonValue* om = sl.get("overlayMetadata"))
	{
		it.title = jtext(om->get("primaryText"));
		std::string meta;
		if (const JsonValue* sr = om->get("secondRow"))
		{
			if (const JsonValue* parts = sr->get("metadataParts"))
			{
				if (parts->type == JsonValue::Array && !parts->arr.empty())
					meta = jtext(parts->arr[0].get("text"));
			}
		}
		size_t dot = meta.find("\xC2\xB7"); // middle dot between views and age
		if (dot != std::string::npos)
		{
			it.views = meta.substr(0, dot);
			it.published = meta.substr(dot + 2);
			btTrim(it.views);
			btTrim(it.published);
		}
		else
		{
			it.views = meta;
			btTrim(it.views);
		}
	}
	if (it.title.empty())
	{
		if (const std::string* acc = sl.getStr("accessibilityText"))
		{
			size_t comma = acc->find(", ");
			it.title = comma == std::string::npos ? *acc : acc->substr(0, comma);
		}
	}
	if (it.title.empty()) it.title = it.videoId;
	return true;
}

bool parseReelItem(const JsonValue& rr, YtItem& it)
{
	const std::string* id = rr.getStr("videoId");
	if (!id || !validVideoId(*id)) return false;
	it = YtItem{};
	it.videoId = *id;
	it.isShort = true;
	it.title = jtext(rr.get("headline"));
	if (it.title.empty()) it.title = jtext(rr.get("primaryText"));
	if (it.title.empty()) it.title = it.videoId;
	it.views = jtext(rr.get("viewCountText"));
	return true;
}

struct TileEndpoint
{
	std::string videoId, channelId, browseId;
	bool reel = false;
	double startSeconds = 0;
};

void readTileEndpoint(const JsonValue* ep, TileEndpoint& out)
{
	if (!ep || ep->type != JsonValue::Object) return;
	if (const JsonValue* inner = ep->get("innertubeCommand")) readTileEndpoint(inner, out);
	for (const char* k : {"watchEndpoint", "reelWatchEndpoint"})
	{
		const JsonValue* w = ep->get(k);
		if (!w || w->type != JsonValue::Object) continue;
		if (std::string(k) == "reelWatchEndpoint") out.reel = true;
		if (out.videoId.empty()) if (const std::string* id = w->getStr("videoId")) out.videoId = *id;
		if (out.channelId.empty()) if (const std::string* cid = w->getStr("channelId")) out.channelId = *cid;
		if (out.startSeconds <= 0 && w->getNum("startTimeSeconds", 0) > 0) out.startSeconds = w->getNum("startTimeSeconds", 0);
	}
	if (const JsonValue* b = ep->get("browseEndpoint"))
	{
		if (const std::string* id = b->getStr("browseId"))
		{
			if (out.browseId.empty()) out.browseId = *id;
			if (out.channelId.empty() && id->size() >= 10 && id->compare(0, 2, "UC") == 0) out.channelId = *id;
		}
	}
}

// TVHTML5 home/subscriptions/history use tileRenderer instead of WEB renderers.
bool parseTileRenderer(const JsonValue& tile, YtItem& it, bool& isShort)
{
	isShort = false;
	const std::string* ct = tile.getStr("contentType");
	if (!ct || (*ct != "TILE_CONTENT_TYPE_VIDEO" && *ct != "TILE_CONTENT_TYPE_REEL" &&
	             *ct != "TILE_CONTENT_TYPE_SHORTS" && *ct != "TILE_CONTENT_TYPE_PLAYLIST"))
		return false;
	TileEndpoint ep;
	if (const JsonValue* osc = tile.get("onSelectCommand")) readTileEndpoint(osc, ep);
	if (ep.videoId.empty()) if (const JsonValue* nav = tile.get("navigationEndpoint")) readTileEndpoint(nav, ep);
	if (*ct == "TILE_CONTENT_TYPE_PLAYLIST")
	{
		std::string pid = ep.browseId;
		if (pid.empty())
		{
			if (const std::string* cid = tile.getStr("contentId"))
			{
				if (cid->compare(0, 2, "VL") == 0) pid = *cid;
				else if (!cid->empty()) pid = "VL" + *cid;
			}
		}
		if (pid.empty()) return false;
		it = YtItem{};
		it.isPlaylist = true;
		it.playlistId = pid;
		it.videoId = pid;
		const JsonValue* md = tile.get("metadata");
		const JsonValue* tm = md ? md->get("tileMetadataRenderer") : nullptr;
		if (tm)
		{
			it.title = jtext(tm->get("title"));
			if (const JsonValue* lines = tm->get("lines"); lines && lines->type == JsonValue::Array && !lines->arr.empty())
			{
				if (const JsonValue* lr = lines->arr[0].get("lineRenderer"))
				{
					if (const JsonValue* items = lr->get("items"); items && items->type == JsonValue::Array)
						for (const auto& item : items->arr)
							if (const JsonValue* li = item.get("lineItemRenderer"))
							{
								std::string t = jtext(li->get("text"));
								if (!t.empty()) { if (!it.channel.empty()) it.channel += " "; it.channel += t; }
							}
				}
			}
		}
		if (it.title.empty()) it.title = pid;
		return true;
	}
	if (ep.videoId.empty()) if (const std::string* cid = tile.getStr("contentId")) ep.videoId = *cid;
	if (!validVideoId(ep.videoId)) return false;
	it = YtItem{};
	it.videoId = ep.videoId;
	it.channelId = ep.channelId;
	if (ep.startSeconds > 0) it.resumeSeconds = ep.startSeconds;
	const JsonValue* md = tile.get("metadata");
	const JsonValue* tm = md ? md->get("tileMetadataRenderer") : nullptr;
	if (tm)
	{
		it.title = jtext(tm->get("title"));
		if (const JsonValue* lines = tm->get("lines"); lines && lines->type == JsonValue::Array)
		{
			if (!lines->arr.empty())
			{
				if (const JsonValue* lr = lines->arr[0].get("lineRenderer"))
				{
					if (const JsonValue* items = lr->get("items"); items && items->type == JsonValue::Array)
					{
						for (const auto& item : items->arr)
						{
							if (const JsonValue* li = item.get("lineItemRenderer"))
							{
								std::string t = jtext(li->get("text"));
								if (!t.empty()) { if (!it.channel.empty()) it.channel += " "; it.channel += t; }
							}
						}
					}
				}
			}
			std::string extra;
			for (size_t li = 1; li < lines->arr.size(); li++)
			{
				const JsonValue* lr = lines->arr[li].get("lineRenderer");
				if (!lr) continue;
				const JsonValue* items = lr->get("items");
				if (!items || items->type != JsonValue::Array) continue;
				for (const auto& item : items->arr)
				{
					if (const JsonValue* li = item.get("lineItemRenderer"))
					{
						std::string t = jtext(li->get("text"));
						btTrim(t);
						if (t.empty() || t == "\xE2\x80\xA2" || t == "\xC2\xB7" || t == "-") continue;
						if (!extra.empty()) extra += " - ";
						extra += t;
					}
				}
			}
			it.views = extra;
		}
	}
	if (it.title.empty()) it.title = it.videoId;
	bool shortStyle = false, live = false;
	if (const JsonValue* hd = tile.get("header"))
	{
		if (const JsonValue* th = hd->get("tileHeaderRenderer"))
		{
			if (const JsonValue* ovs = th->get("thumbnailOverlays"); ovs && ovs->type == JsonValue::Array)
			{
				for (const auto& ov : ovs->arr)
				{
					if (const JsonValue* ts = ov.get("thumbnailOverlayTimeStatusRenderer"))
					{
						std::string st = jtext(ts->get("text"));
						if (it.duration.empty() && validDurationText(st)) it.duration = st;
						if (const std::string* style = ts->getStr("style"))
						{
							if (*style == "SHORTS") shortStyle = true;
							if (*style == "LIVE") live = true;
						}
					}
				}
			}
		}
	}
	if (live) return false;
	const std::string* style = tile.getStr("style");
	isShort = (*ct == "TILE_CONTENT_TYPE_REEL") || (*ct == "TILE_CONTENT_TYPE_SHORTS") || ep.reel || shortStyle ||
	          (style && *style == "TILE_STYLE_YTLR_SHORTS");
	it.isShort = isShort;
	return true;
}

std::vector<YtItem> collectItems(const JsonValue& root, const std::string& skipVideoId, size_t maxItems, bool hideShorts)
{
	std::vector<YtItem> out;
	std::set<std::string> seen;
	std::function<void(const JsonValue&, int)> walk = [&](const JsonValue& v, int depth) {
		if (out.size() >= maxItems || depth > 40) return;
		if (v.type == JsonValue::Object)
		{
			for (const char* key : {"videoRenderer", "compactVideoRenderer", "gridVideoRenderer"})
			{
				if (const JsonValue* vr = v.get(key))
				{
					YtItem it;
					if (parseClassicVideo(*vr, it) && it.videoId != skipVideoId && seen.insert("v:" + it.videoId).second)
					{
						out.push_back(std::move(it));
						if (out.size() >= maxItems) return;
					}
					return;
				}
			}
			if (const JsonValue* tile = v.get("tileRenderer"))
			{
				YtItem it;
				bool shortTile = false;
				if (parseTileRenderer(*tile, it, shortTile) && !(shortTile && hideShorts) &&
				    it.videoId != skipVideoId && seen.insert("v:" + it.videoId).second)
				{
					out.push_back(std::move(it));
					if (out.size() >= maxItems) return;
				}
				return;
			}
			if (const JsonValue* lv = v.get("lockupViewModel"))
			{
				YtItem it;
				if (parseLockup(*lv, it) && it.videoId != skipVideoId && seen.insert("v:" + it.videoId).second)
				{
					out.push_back(std::move(it));
					if (out.size() >= maxItems) return;
				}
				return;
			}
			if (const JsonValue* cr = v.get("channelRenderer"))
			{
				YtItem it;
				if (parseChannelRenderer(*cr, it) && seen.insert("c:" + it.channelId).second)
				{
					out.push_back(std::move(it));
				}
				return;
			}
			if (const JsonValue* sl = v.get("shortsLockupViewModel"))
			{
				if (!hideShorts)
				{
					YtItem it;
					if (parseShortsLockup(*sl, it) && seen.insert("v:" + it.videoId).second)
					{
						out.push_back(std::move(it));
						if (out.size() >= maxItems) return;
					}
				}
				return;
			}
			if (const JsonValue* rr = v.get("reelItemRenderer"))
			{
				if (!hideShorts)
				{
					YtItem it;
					if (parseReelItem(*rr, it) && seen.insert("v:" + it.videoId).second)
					{
						out.push_back(std::move(it));
						if (out.size() >= maxItems) return;
					}
				}
				return;
			}
			for (const auto& kv : v.obj)
			{
				walk(kv.second, depth + 1);
				if (out.size() >= maxItems) return;
			}
		}
		else if (v.type == JsonValue::Array)
		{
			for (const auto& x : v.arr)
			{
				walk(x, depth + 1);
				if (out.size() >= maxItems) return;
			}
		}
	};
	walk(root, 0);
	return out;
}

std::vector<YtSection> collectShelves(const JsonValue& root, size_t maxPerShelf, bool hideShorts)
{
	std::vector<YtSection> out;
	std::set<std::string> titles;
	std::function<void(const JsonValue&, int)> walk = [&](const JsonValue& v, int depth) {
		if (depth > 40) return;
		if (v.type == JsonValue::Object)
		{
			if (const JsonValue* sh = v.get("shelfRenderer"))
			{
				if (sh->type == JsonValue::Object)
				{
					std::string title;
					if (const JsonValue* hdr = sh->get("headerRenderer"))
					{
						if (const JsonValue* shh = hdr->get("shelfHeaderRenderer"))
						{
							if (const JsonValue* al = shh->get("avatarLockup"))
								if (const JsonValue* alr = al->get("avatarLockupRenderer"))
									title = jtext(alr->get("title"));
							if (title.empty()) title = jtext(shh->get("title"));
						}
						if (title.empty()) title = jtext(hdr->get("title"));
					}
					if (title.empty()) title = jtext(sh->get("title"));
					btTrim(title);
					const JsonValue* content = sh->get("content");
					if (!title.empty() && title.size() <= 40 && content && titles.insert(title).second)
					{
						YtSection sec;
						sec.title = title;
						sec.items = collectItems(*content, "", maxPerShelf, hideShorts);
						if (!sec.items.empty()) out.push_back(std::move(sec));
					}
				}
				return; // don't descend into a shelf (its tiles are handled above)
			}
			for (const auto& kv : v.obj) walk(kv.second, depth + 1);
		}
		else if (v.type == JsonValue::Array)
		{
			for (const auto& x : v.arr) walk(x, depth + 1);
		}
	};
	walk(root, 0);
	return out;
}

bool parsePage(const JsonValue& root, bool hideShorts, YtPage& page, std::string& err)
{
	if (root.type != JsonValue::Object) { err = "unexpected response"; return false; }
	YtPage p;
	p.items = collectItems(root, "", MAX_ITEMS, hideShorts);
	p.sections = collectShelves(root, 20, hideShorts);
	p.continuation = continuationToken(root);
	page = std::move(p);
	return true;
}

bool parseNext(const JsonValue& root, const std::string& videoId, bool hideShorts, YtDetails& det, std::string& err)
{
	if (root.type != JsonValue::Object) { err = "unexpected response"; return false; }
	YtDetails d;
	d.videoId = videoId;
	const JsonValue* pri = findKey(root, "videoPrimaryInfoRenderer");
	const JsonValue* sec = findKey(root, "videoSecondaryInfoRenderer");
	if (pri)
	{
		d.title = jtext(pri->get("title"));
		if (const JsonValue* vc = findKey(*pri, "videoViewCountRenderer"))
		{
			if (const JsonValue* v = vc->get("viewCount")) d.views = jtext(v);
			if (d.views.empty()) if (const JsonValue* v = vc->get("shortViewCount")) d.views = jtext(v);
		}
		d.published = jtext(pri->get("dateText"));
	}
	const JsonValue* owner = sec ? sec->get("owner") : nullptr;
	if (owner)
	{
		const JsonValue* vor = owner->get("videoOwnerRenderer");
		if (vor)
		{
			d.channel = jtext(vor->get("title"));
			d.subscribers = jtext(vor->get("subscriberCountText"));
			d.channelId = browseIdFrom(vor->get("navigationEndpoint"));
			if (d.channelId.empty()) d.channelId = browseIdFrom(vor);
		}
	}
	if (sec)
	{
		if (const std::string* c = sec->get("attributedDescription") ? sec->get("attributedDescription")->getStr("content") : nullptr)
			d.description = *c;
		if (d.description.empty()) d.description = jtext(sec->get("description"));
	}
	if (d.subscribers.empty()) d.subscribers = firstSubscriberText(root);
	d.related = collectItems(root, videoId, 20, hideShorts);
	if (findKey(root, "continuationCommand")) d.continuation = continuationToken(root);
	if (d.title.empty()) { err = "video details not found (unavailable?)"; return false; }
	det = std::move(d);
	return true;
}

bool parseChannel(const JsonValue& root, const std::string& channelId, bool hideShorts, YtChannel& ch, std::string& err)
{
	if (root.type != JsonValue::Object) { err = "unexpected response"; return false; }
	YtChannel c;
	c.channelId = channelId;
	const JsonValue* cmr = findKey(root, "channelMetadataRenderer");
	if (cmr)
	{
		if (const std::string* s = cmr->getStr("title")) c.title = *s;
		if (const std::string* s = cmr->getStr("description")) c.description = *s;
		if (const std::string* s = cmr->getStr("externalId")) c.channelId = *s;
		if (const JsonValue* av = cmr->get("avatar")) c.avatarUrl = thumbnailFromClassic(av);
	}
	if (c.title.empty())
	{
		if (const JsonValue* ph = findKey(root, "pageHeaderRenderer"))
		{
			if (const std::string* t = ph->getStr("pageTitle")) c.title = *t;
		}
	}
	if (c.title.empty()) c.title = channelId;
	c.subscribers = firstSubscriberText(root);
	// The channelMetadataRenderer.description is duplicated in many metadata nodes; firstSubscriberText ignores
	// strings longer than 40 chars, so only the short "N subscribers" UI text is picked.
	c.items = collectItems(root, "", 30, hideShorts);
	c.continuation = continuationToken(root);
	ch = std::move(c);
	return true;
}

std::string postBody(YouTubeService::Kind kind, const std::string& key, const std::string& extra)
{
	// Build a JSON body from a small switch (no general serializer needed).
	switch (kind)
	{
	case YouTubeService::Search:
		return "{" + contextJson() + ",\"query\":\"" + jsonEscape(key) + "\"" +
		       (extra.empty() ? "" : ",\"continuation\":\"" + jsonEscape(extra) + "\"") + "}";
	case YouTubeService::Next:
		return "{" + contextJson() + ",\"videoId\":\"" + jsonEscape(key) + "\"}" +
		       (extra.empty() ? "" : "");
	case YouTubeService::Channel:
		if (!extra.empty()) return "{" + contextJson() + ",\"continuation\":\"" + jsonEscape(extra) + "\"}";
		return "{" + contextJson() + ",\"browseId\":\"" + jsonEscape(key) + "\",\"params\":\"" + CHANNEL_VIDEOS_PARAMS + "\"}";
	case YouTubeService::HomeFeed:
		return std::string("{\"context\":{\"client\":{\"hl\":\"en\",\"gl\":\"US\",\"clientName\":\"TVHTML5\",\"clientVersion\":\"") +
		       TV_CLIENT_VERSION + "\"}},\"browseId\":\"FEwhat_to_watch\"}";
	case YouTubeService::AccountBrowse:
	{
		std::string body = std::string("{\"context\":{\"client\":{\"hl\":\"en\",\"gl\":\"US\",\"clientName\":\"TVHTML5\",\"clientVersion\":\"") +
		                   TV_CLIENT_VERSION + "\"}}";
		if (!extra.empty()) body += ",\"continuation\":\"" + jsonEscape(extra) + "\"}";
		else body += ",\"browseId\":\"" + jsonEscape(key) + "\"}";
		return body;
	}
	default:
		return "{}";
	}
}

const char* apiPath(YouTubeService::Kind kind)
{
	switch (kind)
	{
	case YouTubeService::Search: return "search";
	case YouTubeService::Next: return "next";
	case YouTubeService::Channel: return "browse";
	case YouTubeService::HomeFeed: return "browse";
	case YouTubeService::AccountBrowse: return "browse";
	default: return "browse";
	}
}

struct CurlSink
{
	std::string data;
	bool overflow = false;
	uint64_t gen = 0;
	const std::atomic<uint64_t>* cancel = nullptr;
};

size_t writeCb(char* ptr, size_t size, size_t nitems, void* ud)
{
	auto* s = (CurlSink*)ud;
	size_t n = size * nitems;
	if (s->data.size() + n > MAX_RESPONSE) { s->overflow = true; return 0; }
	s->data.append(ptr, n);
	return n;
}

int xferCb(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	auto* s = (CurlSink*)ud;
	return (s->cancel && s->cancel->load() != s->gen) ? 1 : 0;
}

} // namespace

YouTubeService::YouTubeService()
{
	worker_ = std::thread(&YouTubeService::workerLoop, this);
}

YouTubeService::~YouTubeService()
{
	shutdown();
}

void YouTubeService::shutdown()
{
	{
		std::lock_guard<std::mutex> g(m_);
		if (stop_) return;
		stop_ = true;
		hasJob_ = false;
		cancelGen_.fetch_add(1);
	}
	cv_.notify_all();
	if (worker_.joinable()) worker_.join();
	if (curl_)
	{
		curl_easy_cleanup((CURL*)curl_);
		curl_ = nullptr;
	}
}

uint64_t YouTubeService::enqueue(Kind kind, const std::string& key, const std::string& extra)
{
	std::lock_guard<std::mutex> g(m_);
	uint64_t id = ++nextId_;
	job_ = Job{kind, key, extra, id};
	jobGen_ = id;
	hasJob_ = true;
	cancelGen_.store(id);
	latestId_.store(id);
	error_.clear();
	status_.store(Fetching);
	cv_.notify_all();
	return id;
}

uint64_t YouTubeService::search(const std::string& query, const std::string& continuation)
{
	return enqueue(Search, query, continuation);
}

uint64_t YouTubeService::videoDetails(const std::string& videoId)
{
	return enqueue(Next, videoId, "");
}

uint64_t YouTubeService::channel(const std::string& channelId, const std::string& continuation)
{
	return enqueue(Channel, channelId, continuation);
}

uint64_t YouTubeService::homeFeed()
{
	return enqueue(HomeFeed, "", "");
}

uint64_t YouTubeService::accountBrowse(const std::string& browseId, const std::string& continuation)
{
	return enqueue(AccountBrowse, browseId, continuation);
}

std::string YouTubeService::error() const
{
	std::lock_guard<std::mutex> g(m_);
	return error_;
}

YtPage YouTubeService::page() const
{
	std::lock_guard<std::mutex> g(m_);
	return page_;
}

YtDetails YouTubeService::details() const
{
	std::lock_guard<std::mutex> g(m_);
	return details_;
}

YtChannel YouTubeService::channelInfo() const
{
	std::lock_guard<std::mutex> g(m_);
	return channel_;
}

bool YouTubeService::perform(const Job& job, std::string& err)
{
	CURL* c = (CURL*)curl_;
	if (!c)
	{
		c = curl_easy_init();
		if (!c) { err = "curl init failed"; return false; }
		curl_ = c;
	}
	// Reuse the handle (and its live HTTP/2 connection + DNS cache) between feed/details/search
	// requests so each metadata fetch skips a fresh TLS handshake. Options are reset per request.
	curl_easy_reset(c);
	bool isHome = job.kind == HomeFeed || job.kind == AccountBrowse;
	std::string bearer;
	if (isHome)
	{
		bearer = auth_ ? auth_->accessToken() : "";
		if (bearer.empty())
		{
			err = job.kind == HomeFeed ? "sign in to load For You" : "sign in to load account feed";
			return false;
		}
	}
	std::string url = isHome ? "https://youtubei.googleapis.com/youtubei/v1/browse?prettyPrint=false"
	                         : std::string("https://www.youtube.com/youtubei/v1/") + apiPath(job.kind) + "?prettyPrint=false";
	std::string body = postBody(job.kind, job.key, job.extra);
	CurlSink sink;
	sink.gen = job.id;
	sink.cancel = &cancelGen_;
	struct curl_slist* hdrs = nullptr;
	hdrs = curl_slist_append(hdrs, "Content-Type: application/json");
	hdrs = curl_slist_append(hdrs, "Accept: application/json");
	hdrs = curl_slist_append(hdrs, "Accept-Language: en-US,en;q=0.9");
	if (isHome)
	{
		// Authenticated TVHTML5 on youtubei.googleapis.com: Bearer token matched to the TV OAuth client.
		hdrs = curl_slist_append(hdrs, "X-YouTube-Client-Name: 7");
		hdrs = curl_slist_append(hdrs, (std::string("X-YouTube-Client-Version: ") + TV_CLIENT_VERSION).c_str());
		hdrs = curl_slist_append(hdrs, (std::string("Authorization: Bearer ") + bearer).c_str());
	}
	else
	{
		hdrs = curl_slist_append(hdrs, "Origin: https://www.youtube.com");
		hdrs = curl_slist_append(hdrs, "X-YouTube-Client-Name: 1");
		hdrs = curl_slist_append(hdrs, (std::string("X-YouTube-Client-Version: ") + CLIENT_VERSION).c_str());
	}
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_POST, 1L);
	curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.data());
	curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)body.size());
	curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
	curl_easy_setopt(c, CURLOPT_USERAGENT, isHome ? TV_UA : UA);
	curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, ""); // gzip/deflate: metadata JSON compresses well
	// Every endpoint is HTTPS; never follow redirects off HTTPS. Authenticated (TVHTML5) requests carry a
	// Bearer token, so they also refuse redirects entirely instead of relying on libcurl's header stripping.
	curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, isHome ? 0L : 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 3L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 4L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, xferCb);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &sink);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
	CURLcode rc = curl_easy_perform(c);
	long code = 0;
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	curl_slist_free_all(hdrs);
	if (cancelGen_.load() != job.id) { err = "cancelled"; return false; }
	if (rc != CURLE_OK) { err = std::string("network: ") + curl_easy_strerror(rc); return false; }
	if (sink.overflow) { err = "response too large"; return false; }
	if (code != 200) { err = "HTTP " + std::to_string(code); return false; }
	JsonValue root;
	std::string perr;
	if (!btParseJson(sink.data, root, perr)) { err = "invalid JSON: " + perr; return false; }
	bool ok = false;
	bool hideShorts = hideShorts_.load();
	switch (job.kind)
	{
	case Search:
	{
		YtPage p;
		ok = parsePage(root, hideShorts, p, err);
		if (ok) { std::lock_guard<std::mutex> g(m_); page_ = std::move(p); }
		break;
	}
	case Next:
	{
		YtDetails d;
		ok = parseNext(root, job.key, hideShorts, d, err);
		if (ok) { std::lock_guard<std::mutex> g(m_); details_ = std::move(d); }
		break;
	}
	case Channel:
	{
		YtChannel c;
		ok = parseChannel(root, job.key, hideShorts, c, err);
		if (ok) { std::lock_guard<std::mutex> g(m_); channel_ = std::move(c); }
		break;
	}
	case HomeFeed:
	case AccountBrowse:
	{
		YtPage p;
		ok = parsePage(root, hideShorts, p, err);
		if (ok) { std::lock_guard<std::mutex> g(m_); page_ = std::move(p); }
		break;
	}
	default: err = "unknown request"; break;
	}
	return ok;
}

void YouTubeService::workerLoop()
{
	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lk(m_);
			cv_.wait(lk, [&] { return stop_ || hasJob_; });
			if (stop_) break;
			hasJob_ = false;
			job = job_;
		}
		long long t0 = btNowMs();
		std::string err;
		bool ok = perform(job, err);
		if (cancelGen_.load() != job.id) continue; // superseded by a newer request
		{
			std::lock_guard<std::mutex> g(m_);
			error_ = ok ? "" : (err.empty() ? "request failed" : err);
			status_.store(ok ? Ready : Failed);
			resultKind_.store(job.kind);
			resultId_.store(job.id);
			version_.fetch_add(1);
		}
		const char* kn = job.kind == Search ? "search"
		                : (job.kind == Next ? "next"
		                : (job.kind == HomeFeed ? "home" : (job.kind == AccountBrowse ? "account" : "channel")));
		// Never write raw search queries or titles into the on-device log (only their lengths).
		if (ok)
		{
			size_t n = 0;
			std::lock_guard<std::mutex> g(m_);
			if (job.kind == Search || job.kind == HomeFeed || job.kind == AccountBrowse) n = page_.items.size();
			else if (job.kind == Next) n = 1 + details_.related.size();
			else n = channel_.items.size();
			if (job.kind == Search) btLog("yt: search (query_len=%zu) done in %lld ms (%zu items)", job.key.size(), btNowMs() - t0, n);
			else btLog("yt: %s done in %lld ms (%zu items)", kn, btNowMs() - t0, n);
		}
		else
		{
			if (job.kind == Search) btLog("yt: search (query_len=%zu) failed after %lld ms: %s", job.key.size(), btNowMs() - t0, err.c_str());
			else btLog("yt: %s failed after %lld ms: %s", kn, btNowMs() - t0, err.c_str());
		}
	}
}
