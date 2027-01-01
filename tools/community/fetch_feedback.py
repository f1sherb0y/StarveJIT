#!/usr/bin/env python3
"""Direct HTTP feedback fetcher for StarveJIT (Bilibili Comments/DMs + Steam Workshop).

Runs 100% headlessly via Python stdlib HTTP APIs (zero browser automation required):
  1. Bilibili Web APIs (authenticated via ~/.config/starvejit/bilibili_auth.json, mode 0600):
     - Login & WBI signing key extraction: GET https://api.bilibili.com/x/web-interface/nav
     - Cookie refresh status & silent RSA-OAEP CorrespondPath auto-refresh (via ac_time_value
       refresh_token + openssl pkeyutl):
         GET  https://passport.bilibili.com/x/passport-login/web/cookie/info
         GET  https://www.bilibili.com/correspond/1/<rsa_oaep_sha256_hex>
         POST https://passport.bilibili.com/x/passport-login/web/cookie/refresh
         POST https://passport.bilibili.com/x/passport-login/web/confirm/refresh
     - Web ticket auto-renewal (HMAC-SHA256):
         POST https://api.bilibili.com/bapis/bilibili.api.ticket.v1.Ticket/GenWebTicket
     - Chronological video comments + sub-replies (WBI w_rid/wts signed, mode=2):
         GET  https://api.bilibili.com/x/v2/reply/wbi/main
         GET  https://api.bilibili.com/x/v2/reply/reply
     - Direct messages / whispers (including unfollowed users):
         GET  https://api.vc.bilibili.com/session_svr/v1/session_svr/single_unread
         GET  https://api.vc.bilibili.com/session_svr/v1/session_svr/get_sessions
         GET  https://api.vc.bilibili.com/account/v1/user/cards
         GET  https://api.vc.bilibili.com/svr_sync/v1/svr_sync/fetch_session_msgs
     - Message-center unread & reply/@ notifications:
         GET  https://api.bilibili.com/x/msgfeed/unread
         GET  https://api.bilibili.com/x/msgfeed/reply
  2. Steam Workshop Discussions & Main-Page Comments (Workshop ID 3853257361):
     - Forum threads & posts: https://steamcommunity.com/workshop/filedetails/discussions/<id>/
     - Main Workshop page comments: https://steamcommunity.com/sharedfiles/filedetails/?id=<id>
"""

import argparse
import datetime
import hashlib
import hmac
import html
from http.cookies import SimpleCookie
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

DEFAULT_WORKSHOP_ID = 3853257361
DEFAULT_BVID = "BV1GSyPzhEdj"
DEFAULT_AUTH_PATH = Path(
    os.environ.get(
        "STARVEJIT_BILIBILI_AUTH",
        os.path.expanduser("~/.config/starvejit/bilibili_auth.json"),
    )
)

DEFAULT_UA = (
    "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 "
    "(KHTML, like Gecko) Chrome/136.0.0.0 Safari/537.36"
)

# Official Bilibili Web Cookie Refresh RSA-OAEP (SHA-256) public key.
BILI_CORRESPOND_PUBKEY = """-----BEGIN PUBLIC KEY-----
MIGfMA0GCSqGSIb3DQEBAQUAA4GNADCBiQKBgQDLgd2OAkcGVtoE3ThUREbio0Eg
Uc/prcajMKXvkCKFCWhJYJcLkcM2DKKcSeFpD/j6Boy538YXnR6VhcuUJOhH2x71
nzPjfdTcqMz7djHum0qSZA0AyCBDABUqCrfNgCiJ00Ra7GmRj+YCK1NJEuewlb40
JNrRuoEUXpabUzGB8QIDAQAB
-----END PUBLIC KEY-----
"""

WBI_MIXIN_KEY_ENC_TAB = [
    46, 47, 18, 2, 53, 8, 23, 32, 15, 50, 10, 31, 58, 3, 45, 35, 27, 43, 5, 49,
    33, 9, 42, 19, 29, 28, 14, 39, 12, 38, 41, 13, 37, 48, 7, 16, 24, 55, 40,
    61, 26, 17, 0, 1, 60, 51, 30, 4, 22, 25, 54, 21, 56, 59, 6, 63, 57, 62, 11,
    36, 20, 34, 44, 52,
]

# Known Bilibili system/marketing notification UIDs to omit from bug-triage DMs unless --include-bots.
BILI_SYSTEM_TALKER_UIDS = {
    12433090,         # 哔哩哔哩游戏
    39627524,         # 食贫道 charging broadcast
    253567774,        # biligrok bot
    458165375,        # 哔哩哔哩课堂
    844424930131964,  # System security/report card
    844424930131965,  # System VIP/charging card
    844424930131966,  # Creator milestone card
}

CST = datetime.timezone(datetime.timedelta(hours=8))


def fmt_ts(ts) -> str:
    if not ts:
        return "?"
    val = float(ts)
    if val > 1e14:
        val /= 1e6
    elif val > 1e12:
        val /= 1e3
    return datetime.datetime.fromtimestamp(val, CST).strftime("%Y-%m-%d %H:%M:%S")


def norm_unix_sec(ts) -> float:
    if not ts:
        return 0.0
    val = float(ts)
    if val > 1e14:
        return val / 1e6
    if val > 1e12:
        return val / 1e3
    return val


def save_auth_atomic(path: Path, payload: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    os.chmod(path.parent, 0o700)
    tmp_path = path.with_suffix(".json.tmp")
    fd = os.open(str(tmp_path), os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w", encoding="utf-8") as f:
        json.dump(payload, f, ensure_ascii=False, indent=2)
    os.chmod(tmp_path, 0o600)
    os.replace(tmp_path, path)


def get_wbi_mixin_key(orig: str) -> str:
    return "".join(orig[i] for i in WBI_MIXIN_KEY_ENC_TAB)[:32]


def sign_wbi_params(params: dict, img_key: str, sub_key: str) -> str:
    mixin_key = get_wbi_mixin_key(img_key + sub_key)
    p = dict(params)
    p["wts"] = round(time.time())
    p = dict(sorted(p.items()))
    p = {
        k: "".join(ch for ch in str(v) if ch not in "!'()*")
        for k, v in p.items()
    }
    query = urllib.parse.urlencode(p)
    p["w_rid"] = hashlib.md5((query + mixin_key).encode("utf-8")).hexdigest()
    return urllib.parse.urlencode(p)


def rsa_oaep_sha256_hex(plaintext: str) -> str:
    import tempfile

    with tempfile.NamedTemporaryFile("w", suffix=".pem", delete=True) as kf:
        kf.write(BILI_CORRESPOND_PUBKEY)
        kf.flush()
        res = subprocess.run(
            [
                "openssl",
                "pkeyutl",
                "-encrypt",
                "-pubin",
                "-inkey",
                kf.name,
                "-pkeyopt",
                "rsa_padding_mode:oaep",
                "-pkeyopt",
                "rsa_oaep_md:sha256",
                "-pkeyopt",
                "rsa_mgf1_md:sha256",
            ],
            input=plaintext.encode("utf-8"),
            capture_output=True,
            check=True,
        )
    return res.stdout.hex()


class BilibiliClient:
    def __init__(self, auth_path: Path):
        self.auth_path = auth_path
        if not auth_path.is_file():
            raise FileNotFoundError(
                f"Missing Bilibili credentials file: {auth_path}\n"
                "Save cookies + refresh_token (ac_time_value) to ~/.config/starvejit/bilibili_auth.json (0600)."
            )
        with auth_path.open("r", encoding="utf-8") as f:
            self.auth = json.load(f)
        self.cookies: dict[str, str] = dict(self.auth.get("cookies") or {})
        self.ua: str = self.auth.get("user_agent") or DEFAULT_UA
        self.mid: int = int(self.auth.get("mid") or self.cookies.get("DedeUserID") or 0)
        self.img_key: str = ""
        self.sub_key: str = ""

    def _cookie_header(self) -> str:
        return "; ".join(f"{k}={v}" for k, v in self.cookies.items() if v is not None)

    def _ingest_set_cookies(self, headers) -> bool:
        changed = False
        for raw in headers.get_all("Set-Cookie") or []:
            sc = SimpleCookie()
            sc.load(raw)
            for name, morsel in sc.items():
                if morsel.value and self.cookies.get(name) != morsel.value:
                    self.cookies[name] = morsel.value
                    changed = True
        return changed

    def request_raw(
        self,
        method: str,
        url: str,
        *,
        form: dict | None = None,
        referer: str = "https://www.bilibili.com/",
    ) -> tuple[int, str, object]:
        body = urllib.parse.urlencode(form).encode("utf-8") if form is not None else None
        hdrs = {
            "Cookie": self._cookie_header(),
            "User-Agent": self.ua,
            "Referer": referer,
            "Accept": "application/json, text/plain, */*",
        }
        if form is not None:
            hdrs["Content-Type"] = "application/x-www-form-urlencoded"
        req = urllib.request.Request(url, data=body, headers=hdrs, method=method)
        with urllib.request.urlopen(req, timeout=25) as resp:
            cookie_changed = self._ingest_set_cookies(resp.headers)
            if cookie_changed:
                self.persist()
            text = resp.read().decode("utf-8", errors="replace")
            return resp.status, text, resp.headers

    def get_json(self, url: str, *, referer: str = "https://www.bilibili.com/") -> dict:
        _, text, _ = self.request_raw("GET", url, referer=referer)
        return json.loads(text)

    def post_json(
        self, url: str, form: dict, *, referer: str = "https://www.bilibili.com/"
    ) -> dict:
        _, text, _ = self.request_raw("POST", url, form=form, referer=referer)
        return json.loads(text)

    def persist(self) -> None:
        self.auth["cookies"] = self.cookies
        self.auth["updated_at"] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        save_auth_atomic(self.auth_path, self.auth)

    def maybe_renew_bili_ticket(self) -> None:
        exp = int(self.cookies.get("bili_ticket_expires") or 0)
        if exp > int(time.time()) + 3600:
            return
        ts = str(int(time.time()))
        hexsign = hmac.new(b"XgwSnGZ1p", f"ts{ts}".encode("utf-8"), hashlib.sha256).hexdigest()
        q = urllib.parse.urlencode(
            {
                "key_id": "ec02",
                "hexsign": hexsign,
                "context[ts]": ts,
                "csrf": self.cookies.get("bili_jct", ""),
            }
        )
        try:
            res = self.post_json(
                f"https://api.bilibili.com/bapis/bilibili.api.ticket.v1.Ticket/GenWebTicket?{q}",
                {},
            )
            data = res.get("data") or {}
            ticket = data.get("ticket")
            created = int(data.get("created_at") or time.time())
            ttl = int(data.get("ttl") or 259200)
            if ticket:
                self.cookies["bili_ticket"] = ticket
                self.cookies["bili_ticket_expires"] = str(created + ttl)
                self.persist()
        except Exception:
            pass

    def verify_and_refresh_auth(self, *, force_refresh: bool = False) -> dict:
        self.maybe_renew_bili_ticket()
        nav = self.get_json("https://api.bilibili.com/x/web-interface/nav")
        nav_data = nav.get("data") or {}
        wbi_img = nav_data.get("wbi_img") or {}
        if wbi_img.get("img_url") and wbi_img.get("sub_url"):
            self.img_key = wbi_img["img_url"].rsplit("/", 1)[1].split(".")[0]
            self.sub_key = wbi_img["sub_url"].rsplit("/", 1)[1].split(".")[0]

        if not nav_data.get("isLogin"):
            raise RuntimeError(
                f"Bilibili session is not logged in (code={nav.get('code')}, msg={nav.get('message')})."
            )
        self.mid = int(nav_data.get("mid") or self.mid)

        cinfo = self.get_json(
            "https://passport.bilibili.com/x/passport-login/web/cookie/info",
            referer="https://passport.bilibili.com/",
        )
        cdata = cinfo.get("data") or {}
        need_refresh = bool(cdata.get("refresh")) or force_refresh
        refreshed = False
        if need_refresh and self.auth.get("refresh_token"):
            ts_ms = int(cdata.get("timestamp") or int(time.time() * 1000))
            corr_hex = rsa_oaep_sha256_hex(f"refresh_{ts_ms}")
            _, html_doc, _ = self.request_raw(
                "GET",
                f"https://www.bilibili.com/correspond/1/{corr_hex}",
                referer="https://www.bilibili.com/",
            )
            m = re.search(r'<div id="1-name">([^<]+)</div>', html_doc)
            if not m:
                raise RuntimeError("Failed to extract refresh_csrf from Bilibili correspond page")
            refresh_csrf = m.group(1).strip()
            old_refresh_token = self.auth["refresh_token"]
            old_csrf = self.cookies.get("bili_jct", "")
            r_res = self.post_json(
                "https://passport.bilibili.com/x/passport-login/web/cookie/refresh",
                {
                    "csrf": old_csrf,
                    "refresh_csrf": refresh_csrf,
                    "source": "main_web",
                    "refresh_token": old_refresh_token,
                },
                referer="https://passport.bilibili.com/",
            )
            if r_res.get("code") != 0:
                raise RuntimeError(f"Bilibili cookie/refresh failed: {r_res}")
            new_rt = (r_res.get("data") or {}).get("refresh_token")
            if new_rt:
                self.auth["refresh_token"] = new_rt
                self.persist()
            self.post_json(
                "https://passport.bilibili.com/x/passport-login/web/confirm/refresh",
                {
                    "csrf": self.cookies.get("bili_jct", ""),
                    "refresh_token": old_refresh_token,
                },
                referer="https://passport.bilibili.com/",
            )
            refreshed = True

        return {
            "mid": self.mid,
            "uname": nav_data.get("uname"),
            "cookie_refresh_needed": bool(cdata.get("refresh")),
            "cookie_refreshed": refreshed,
            "has_refresh_token": bool(self.auth.get("refresh_token")),
        }

    def fetch_video_comments(
        self, bvid: str, *, since_ts: float = 0.0, max_comments: int = 80
    ) -> dict:
        vinfo = self.get_json(f"https://api.bilibili.com/x/web-interface/view?bvid={bvid}")
        if vinfo.get("code") != 0:
            raise RuntimeError(f"Failed to query video {bvid}: {vinfo}")
        vdata = vinfo["data"]
        aid = vdata["aid"]
        roots = []
        seen = set()
        next_offset = ""

        while True:
            pagination = json.dumps({"offset": next_offset}, separators=(",", ":"))
            q = sign_wbi_params(
                {
                    "oid": aid,
                    "type": 1,
                    "mode": 2,  # Strict reverse chronological order
                    "plat": 1,
                    "web_location": 1315875,
                    "pagination_str": pagination,
                },
                self.img_key,
                self.sub_key,
            )
            res = self.get_json(
                f"https://api.bilibili.com/x/v2/reply/wbi/main?{q}",
                referer=f"https://www.bilibili.com/video/{bvid}/",
            )
            if res.get("code") != 0:
                raise RuntimeError(f"WBI reply fetch error: {res}")
            rdata = res.get("data") or {}
            upper_top = (rdata.get("upper") or {}).get("top")
            extra_tops = [upper_top] if isinstance(upper_top, dict) else []
            page_items = extra_tops + (rdata.get("top_replies") or []) + (rdata.get("replies") or [])
            for item in page_items:
                rpid = item.get("rpid_str") or str(item.get("rpid"))
                if rpid not in seen:
                    seen.add(rpid)
                    roots.append(item)
            cursor = rdata.get("cursor") or {}
            next_offset = ((cursor.get("pagination_reply") or {}).get("next_offset")) or ""
            # Never break early on root ctime < since_ts: an old root thread can have brand-new sub-replies!
            if cursor.get("is_end") or not next_offset:
                break
            time.sleep(0.12)

        roots.sort(key=lambda r: r.get("ctime") or 0, reverse=True)
        out_threads = []
        for r in roots:
            rpid = r.get("rpid_str") or str(r.get("rpid"))
            rcount = int(r.get("rcount") or 0)
            subs = list(r.get("replies") or [])
            if rcount > len(subs):
                subs = []
                seen_sub = set()
                pages = (rcount + 19) // 20
                for pn in range(1, pages + 1):
                    sr = self.get_json(
                        f"https://api.bilibili.com/x/v2/reply/reply?oid={aid}&type=1&root={rpid}&ps=20&pn={pn}",
                        referer=f"https://www.bilibili.com/video/{bvid}/",
                    )
                    page_subs = (sr.get("data") or {}).get("replies") or []
                    for s in page_subs:
                        sid = s.get("rpid_str") or str(s.get("rpid"))
                        if sid not in seen_sub:
                            seen_sub.add(sid)
                            subs.append(s)
                    if not page_subs:
                        break
                    time.sleep(0.08)
            newest_ts = max(
                [float(r.get("ctime") or 0)] + [float(s.get("ctime") or 0) for s in subs]
            )
            if since_ts > 0 and newest_ts < since_ts:
                continue
            out_threads.append(
                {
                    "rpid": rpid,
                    "ctime": int(r.get("ctime") or 0),
                    "time": fmt_ts(r.get("ctime")),
                    "newest_activity_time": fmt_ts(newest_ts),
                    "newest_activity_ts": newest_ts,
                    "author": (r.get("member") or {}).get("uname") or "?",
                    "mid": (r.get("member") or {}).get("mid"),
                    "likes": int(r.get("like") or 0),
                    "rcount": rcount,
                    "parent_map": {
                        (s.get("rpid_str") or str(s.get("rpid"))): str(s.get("parent_str") or s.get("parent") or rpid)
                        for s in subs
                    },
                    "message": ((r.get("content") or {}).get("message") or "").strip(),
                    "replies": [
                        {
                            "rpid": s.get("rpid_str") or str(s.get("rpid")),
                            "parent": str(s.get("parent_str") or s.get("parent") or rpid),
                            "ctime": int(s.get("ctime") or 0),
                            "time": fmt_ts(s.get("ctime")),
                            "author": (s.get("member") or {}).get("uname") or "?",
                            "mid": (s.get("member") or {}).get("mid"),
                            "message": ((s.get("content") or {}).get("message") or "").strip(),
                        }
                        for s in subs
                    ],
                }
            )

        out_threads.sort(key=lambda t: t["newest_activity_ts"], reverse=True)
        if max_comments > 0:
            out_threads = out_threads[:max_comments]
        return {
            "bvid": bvid,
            "aid": aid,
            "title": vdata.get("title"),
            "stat": vdata.get("stat"),
            "threads": out_threads,
        }

    def fetch_dms(
        self,
        *,
        since_ts: float = 0.0,
        max_dms: int = 25,
        include_bots: bool = False,
    ) -> list[dict]:
        session_map: dict[tuple[int, int], dict] = {}
        for stype in (1, 4, 9):
            res = self.get_json(
                "https://api.vc.bilibili.com/session_svr/v1/session_svr/get_sessions"
                f"?session_type={stype}&group_fold=0&unfollow_fold=0&sort_rule=2&build=0&mobi_app=web",
                referer="https://message.bilibili.com/",
            )
            for s in (res.get("data") or {}).get("session_list") or []:
                tid = int(s.get("talker_id") or 0)
                st = int(s.get("session_type") or stype)
                if not tid:
                    continue
                if not include_bots and tid in BILI_SYSTEM_TALKER_UIDS:
                    continue
                if (tid, st) not in session_map:
                    session_map[(tid, st)] = s

        sessions = sorted(
            session_map.values(),
            key=lambda s: norm_unix_sec(s.get("session_ts")),
            reverse=True,
        )
        if since_ts > 0:
            sessions = [s for s in sessions if norm_unix_sec(s.get("session_ts")) >= since_ts]
        sessions = sessions[:max_dms]

        uids = sorted({int(s["talker_id"]) for s in sessions})
        cards: dict[int, dict] = {}
        if uids:
            cres = self.get_json(
                "https://api.vc.bilibili.com/account/v1/user/cards"
                f"?uids={','.join(str(u) for u in uids)}&build=0&mobi_app=web",
                referer="https://message.bilibili.com/",
            )
            for c in cres.get("data") or []:
                if isinstance(c, dict) and c.get("mid"):
                    cards[int(c["mid"])] = c

        out = []
        for s in sessions:
            tid = int(s["talker_id"])
            st = int(s.get("session_type") or 1)
            mres = self.get_json(
                "https://api.vc.bilibili.com/svr_sync/v1/svr_sync/fetch_session_msgs"
                f"?talker_id={tid}&session_type={st}&size=30&build=0&mobi_app=web",
                referer="https://message.bilibili.com/",
            )
            raw_msgs = sorted(
                (mres.get("data") or {}).get("messages") or [],
                key=lambda m: m.get("timestamp") or 0,
            )
            uname = (cards.get(tid) or {}).get("name") or f"uid:{tid}"
            parsed_msgs = []
            for m in raw_msgs:
                mts = norm_unix_sec(m.get("timestamp"))
                if since_ts > 0 and mts < since_ts:
                    continue
                mtype = int(m.get("msg_type") or 0)
                if mtype == 18:
                    continue  # System hint banner ("对方主动回复或关注你前，最多发送1条消息")
                raw_c = m.get("content") or ""
                try:
                    obj = json.loads(raw_c) if isinstance(raw_c, str) and raw_c.startswith("{") else raw_c
                except Exception:
                    obj = raw_c
                if isinstance(obj, dict):
                    if "content" in obj:
                        text = str(obj["content"])
                    elif "url" in obj:
                        text = f"[IMAGE] {obj.get('url')}"
                    elif "title" in obj:
                        text = f"[CARD] {obj.get('title')} {obj.get('desc', '')}".strip()
                    else:
                        text = json.dumps(obj, ensure_ascii=False)
                else:
                    text = str(obj)
                parsed_msgs.append(
                    {
                        "timestamp": int(mts),
                        "time": fmt_ts(mts),
                        "sender": "ME" if int(m.get("sender_uid") or 0) == self.mid else uname,
                        "msg_type": mtype,
                        "text": text.strip(),
                    }
                )
            if not parsed_msgs:
                continue
            out.append(
                {
                    "talker_id": tid,
                    "user": uname,
                    "unread_count": int(s.get("unread_count") or 0),
                    "last_time": fmt_ts(s.get("session_ts")),
                    "messages": parsed_msgs,
                }
            )
        return out


def _strip_html(raw_html: str) -> str:
    txt = re.sub(r"<br\s*/?>", "\n", raw_html, flags=re.I)
    txt = re.sub(r"<[^>]+>", "", txt)
    txt = html.unescape(txt)
    lines = [ln.strip() for ln in txt.splitlines()]
    return "\n".join(ln for ln in lines if ln)


def _http_get_html(url: str, *, retries: int = 3) -> str:
    for attempt in range(retries):
        req = urllib.request.Request(
            url,
            headers={
                "User-Agent": DEFAULT_UA,
                "Accept-Language": "zh-CN,zh;q=0.9,en-US;q=0.8,en;q=0.7",
            },
        )
        try:
            with urllib.request.urlopen(req, timeout=25) as resp:
                return resp.read().decode("utf-8", errors="replace")
        except urllib.error.HTTPError as exc:
            if exc.code == 429 and attempt + 1 < retries:
                time.sleep(2.5 * (attempt + 1))
                continue
            raise
    raise RuntimeError(f"Unreachable retry exhaustion for {url}")


def _parse_steam_comments(doc: str, *, max_comments: int = 50) -> list[dict]:
    starts = [m.start() for m in re.finditer(r'id="comment_(\d+)"', doc)]
    out = []
    for idx, pos in enumerate(starts):
        end = starts[idx + 1] if idx + 1 < len(starts) else min(len(doc), pos + 16000)
        blk = doc[pos:end]
        au = re.search(r'class="[^"]*commentthread_author_link[^"]*"[^>]*>(.*?)</a>', blk, re.S)
        ts_m = re.search(
            r'class="[^"]*commentthread_comment_timestamp[^"]*"[^>]*data-timestamp="(\d+)"',
            blk,
            re.S,
        ) or re.search(r'data-timestamp="(\d+)"', blk)
        dt = re.search(r'class="[^"]*commentthread_comment_timestamp[^"]*"[^>]*>(.*?)</span>', blk, re.S)
        date_str = (
            fmt_ts(int(ts_m.group(1)))
            if ts_m
            else (_strip_html(dt.group(1)) if dt and _strip_html(dt.group(1)) else "?")
        )
        # Match comment body cleanly up to closing commentthread_comment_text div (handles <blockquote class="bb_blockquote">)
        tx = re.search(
            r'id="comment_content_\d+"[^>]*>(.*?)</div>\s*(?:<div class="commentthread_comment_actions"|</div>\s*</div>)',
            blk,
            re.S,
        ) or re.search(r'id="comment_content_\d+"[^>]*>(.*?)</div>', blk, re.S)
        out.append(
            {
                "author": _strip_html(au.group(1)) if au else "?",
                "date": date_str,
                "timestamp": int(ts_m.group(1)) if ts_m else 0,
                "text": _strip_html(tx.group(1)) if tx else "",
            }
        )
        if len(out) >= max_comments:
            break
    return out


def fetch_steam_workshop(workshop_id: int, *, max_comments: int = 25) -> dict:
    disc_url = f"https://steamcommunity.com/workshop/filedetails/discussions/{workshop_id}/"
    disc_doc = _http_get_html(disc_url)

    thread_urls = []
    seen_urls = set()
    topic_pat = rf"https://steamcommunity\.com/workshop/filedetails/discussion/{workshop_id}/[^\"'\s<>?]+"
    for m in re.finditer(topic_pat, disc_doc):
        u = m.group(0).rstrip("/") + "/"
        if u not in seen_urls:
            seen_urls.add(u)
            thread_urls.append(u)

    subforum_urls = sorted(
        set(
            re.findall(
                rf"https://steamcommunity\.com/workshop/filedetails/discussions/{workshop_id}/\d+/?",
                disc_doc,
            )
        )
    )
    for sf_url in subforum_urls:
        time.sleep(0.25)
        sf_doc = _http_get_html(sf_url)
        for m in re.finditer(topic_pat, sf_doc):
            u = m.group(0).rstrip("/") + "/"
            if u not in seen_urls:
                seen_urls.add(u)
                thread_urls.append(u)

    threads = []
    for turl in thread_urls:
        time.sleep(0.35)
        tdoc = _http_get_html(turl)
        title_m = re.search(r'class="topic"[^>]*>(.*?)</div>', tdoc, re.S) or re.search(
            r"<title>(.*?)(?:::.*?)?</title>", tdoc, re.S
        )
        op_author_m = re.search(r'forum_op_author"[^>]*>(.*?)</a>', tdoc, re.S)
        op_ts_m = re.search(r'class="forum_op"[^>]*>.*?data-timestamp="(\d+)"', tdoc, re.S)
        op_date_m = re.search(r'id="forum_op_header_[^"]+".*?<span class="date"[^>]*>(.*?)</span>', tdoc, re.S)
        op_body_m = re.search(r'id="forum_op_content_[^"]+"[^>]*>(.*?)</div>', tdoc, re.S) or re.search(
            r'<div class="forum_op"[^>]*>.*?<div class="content"[^>]*>(.*?)</div>', tdoc, re.S
        )
        op_date_str = (
            fmt_ts(int(op_ts_m.group(1)))
            if op_ts_m
            else (_strip_html(op_date_m.group(1)) if op_date_m and _strip_html(op_date_m.group(1)) else "?")
        )

        replies = _parse_steam_comments(tdoc, max_comments=50)
        ft_m = re.search(
            r'InitializeCommentThread\(\s*"ForumTopic",\s*"ForumTopic_(\d+)_(\d+)_(\d+)"',
            tdoc,
        )
        if ft_m and len(replies) >= 15:
            owner_sid, gid_forum, gid_topic = ft_m.groups()
            ft_render = (
                f"https://steamcommunity.com/comment/ForumTopic/render/"
                f"{owner_sid}/{gid_forum}/?start=0&count=50&feature2={gid_topic}"
            )
            try:
                ft_json = json.loads(_http_get_html(ft_render))
                if ft_json.get("comments_html"):
                    replies = _parse_steam_comments(ft_json["comments_html"], max_comments=50)
            except Exception:
                pass

        threads.append(
            {
                "url": turl,
                "title": _strip_html(title_m.group(1)) if title_m else turl,
                "op_author": _strip_html(op_author_m.group(1)) if op_author_m else "?",
                "op_date": op_date_str,
                "op_text": _strip_html(op_body_m.group(1)) if op_body_m else "",
                "replies": replies,
            }
        )

    time.sleep(0.35)
    main_url = f"https://steamcommunity.com/sharedfiles/filedetails/?id={workshop_id}"
    main_doc = _http_get_html(main_url)
    # Try Steam's lightweight JSON comment renderer if CommentThread owner ID is present for >10 comments
    comments = _parse_steam_comments(main_doc, max_comments=max_comments)
    ct_m = re.search(
        r'InitializeCommentThread\(\s*"PublishedFile_Public",\s*"PublishedFile_Public_(\d+)_(\d+)"',
        main_doc,
    )
    if ct_m and max_comments > len(comments):
        owner_sid, file_id = ct_m.group(1), ct_m.group(2)
        render_url = (
            f"https://steamcommunity.com/comment/PublishedFile_Public/render/"
            f"{owner_sid}/{file_id}/?start=0&count={max_comments}"
        )
        try:
            r_json = json.loads(_http_get_html(render_url))
            if r_json.get("comments_html"):
                comments = _parse_steam_comments(
                    r_json["comments_html"], max_comments=max_comments
                )
        except Exception:
            pass

    return {
        "workshop_id": workshop_id,
        "discussions_url": disc_url,
        "threads": threads,
        "comments": comments,
    }


def print_report(result: dict) -> None:
    if "bilibili_auth" in result:
        a = result["bilibili_auth"]
        print(
            f"[Bilibili Auth] OK — uname={a['uname']} (mid={a['mid']}) "
            f"refresh_needed={a['cookie_refresh_needed']} refreshed={a['cookie_refreshed']} "
            f"has_refresh_token={a['has_refresh_token']}"
        )

    if "steam" in result:
        st = result["steam"]
        print(f"\n=== Steam Workshop ({st['workshop_id']}) Discussions ({len(st['threads'])}) ===")
        for t in st["threads"]:
            print(f"\n[Thread] {t['title']} ({t['url']})")
            print(f"  OP ({t['op_author']} @ {t['op_date']}): {t['op_text'][:200]}")
            for idx, r in enumerate(t["replies"], 1):
                body = r["text"].replace("\n", "\n      ")
                print(f"  -> [#{idx}] {r['author']} ({r['date']}):\n      {body}")
        print(f"\n=== Steam Workshop ({st['workshop_id']}) Latest Comments ({len(st['comments'])}) ===")
        for idx, c in enumerate(st["comments"], 1):
            body = c["text"].replace("\n", " | ")
            print(f"  [#{idx}] {c['date']} | {c['author']}: {body}")

    if "bilibili_dms" in result:
        dms = result["bilibili_dms"]
        print(f"\n=== Bilibili Direct Messages ({len(dms)} active conversations) ===")
        for idx, dm in enumerate(dms, 1):
            print(
                f"\n[DM #{idx}] {dm['user']} (uid={dm['talker_id']}, unread={dm['unread_count']}, last={dm['last_time']})"
            )
            for m in dm["messages"][-12:]:
                body = m["text"].replace("\n", "\n      ")
                print(f"  [{m['time']}] {m['sender']}: {body}")

    if "bilibili_comments" in result:
        bc = result["bilibili_comments"]
        stat = bc.get("stat") or {}
        print(
            f"\n=== Bilibili Video Comments: {bc['bvid']} ({bc['title']}) "
            f"[views={stat.get('view')}, replies={stat.get('reply')}, shown={len(bc['threads'])}] ==="
        )
        for idx, th in enumerate(bc["threads"], 1):
            body = th["message"].replace("\n", "\n    ")
            print(f"\n[Comment #{idx}] {th['time']} | {th['author']} (likes={th['likes']}):\n    {body}")
            for sr in th["replies"]:
                sbody = sr["message"].replace("\n", "\n       ")
                print(f"    -> [{sr['time']}] {sr['author']}: {sbody}")


def main() -> int:
    ap = argparse.ArgumentParser(description="Fetch StarveJIT community feedback without a browser.")
    ap.add_argument(
        "--source",
        choices=("all", "bilibili", "bilibili-comments", "bilibili-dms", "steam"),
        default="all",
    )
    ap.add_argument("--auth-file", type=Path, default=DEFAULT_AUTH_PATH)
    ap.add_argument("--bvid", default=DEFAULT_BVID)
    ap.add_argument("--workshop-id", type=int, default=DEFAULT_WORKSHOP_ID)
    ap.add_argument("--since-days", type=float, default=14.0, help="0 = no time cutoff")
    ap.add_argument("--max-comments", type=int, default=40)
    ap.add_argument("--max-dms", type=int, default=20)
    ap.add_argument("--include-bots", action="store_true")
    ap.add_argument("--check-auth", action="store_true", help="Only verify/refresh Bilibili auth")
    ap.add_argument("--force-refresh", action="store_true", help="Force Bilibili cookie refresh test")
    ap.add_argument("--json-out", type=Path, default=None)
    args = ap.parse_args()

    since_ts = (time.time() - args.since_days * 86400.0) if args.since_days > 0 else 0.0
    result: dict = {}

    if args.check_auth:
        bili = BilibiliClient(args.auth_file)
        result["bilibili_auth"] = bili.verify_and_refresh_auth(force_refresh=args.force_refresh)
        print_report(result)
        return 0

    if args.source in ("all", "steam"):
        result["steam"] = fetch_steam_workshop(args.workshop_id, max_comments=args.max_comments)

    if args.source in ("all", "bilibili", "bilibili-comments", "bilibili-dms"):
        bili = BilibiliClient(args.auth_file)
        result["bilibili_auth"] = bili.verify_and_refresh_auth(force_refresh=args.force_refresh)
        if args.source in ("all", "bilibili", "bilibili-dms"):
            result["bilibili_dms"] = bili.fetch_dms(
                since_ts=since_ts,
                max_dms=args.max_dms,
                include_bots=args.include_bots,
            )
        if args.source in ("all", "bilibili", "bilibili-comments"):
            result["bilibili_comments"] = bili.fetch_video_comments(
                args.bvid,
                since_ts=since_ts,
                max_comments=args.max_comments,
            )

    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        with args.json_out.open("w", encoding="utf-8") as f:
            json.dump(result, f, ensure_ascii=False, indent=2)

    print_report(result)
    return 0


if __name__ == "__main__":
    sys.exit(main())
