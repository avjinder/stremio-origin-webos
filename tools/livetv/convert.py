#!/usr/bin/env python3
"""Turns a list of sources into channels.ini, the file the app reads for your own channels (src/core/mychannels.c).

    tools/livetv/refresh.sh                                                    # assets/radio.txt -> assets/channels.ini
    python3 tools/livetv/convert.py ~/radio.txt > assets/channels.ini
    python3 tools/livetv/convert.py ~/radio.txt --no-check > assets/channels.ini    # without trying each source

The input is "Name;url" lines, or an .m3u (#EXTINF lines; tvg-logo becomes the poster). Each source is tried the way
the app tries a live source (its playlist, then its first piece of media): video or audio is read from what it sends,
and one that answers with nothing playable is written with "enabled = no" and the reason, hidden but kept, to fix or
delete by hand. After this the file is yours to edit; the app picks up each edit by itself.
"""
import concurrent.futures as cf, os, re, sys, urllib.parse, urllib.request

HEADER = """\
# Live TV's channels for Palantir, made from assets/radio.txt by tools/livetv/refresh.sh (and by every build when
# radio.txt changed). Edit radio.txt, not this file: this one is written over. The app picks up a change within a few seconds.
#
# One block per source:
#
#   [Name shown in the app]          names must all differ
#   url     = https://...            an HLS stream (.m3u8), an audio stream, or a YouTube link
#   kind    = video                  video | audio  (Live TV > All channels shows both; Video and Audio tabs show one)
#   live    = yes                    yes | no       (a live broadcast, or something to watch from the start)
#   poster  = https://...            optional: a logo or picture for its card (PNG, JPEG or WebP)
#   enabled = yes                    optional: no hides it without deleting it
#
# A line starting with # is a comment, and so is anything after " #" on a line.
"""
UA = {"User-Agent": "Mozilla/5.0 (Web0S; Linux) StremioOrigin"}


def read_sources(text):
    out = []
    if "#EXTINF" in text:
        info = None
        for line in text.splitlines():
            line = line.strip()
            if line.startswith("#EXTINF"):
                attrs = dict(re.findall(r'([\w-]+)="([^"]*)"', line))
                info = (line.rsplit(",", 1)[-1].strip() or attrs.get("tvg-name", "Channel"), attrs.get("tvg-logo", ""))
            elif line and not line.startswith("#") and info:
                out.append({"name": info[0], "url": line, "poster": info[1]}); info = None
    else:
        for line in text.splitlines():
            line = line.strip()
            if line and not line.startswith("#") and ";" in line:
                name, url = (p.strip() for p in line.split(";", 1))
                if name and url: out.append({"name": name, "url": url, "poster": ""})
    seen = {}
    for s in out:                                   # names must differ: a second one gets a number
        n = seen.get(s["name"], 0); seen[s["name"]] = n + 1
        if n: s["name"] = f"{s['name']} ({n + 1})"
    return out


def get(url, n=4096):
    r = urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=8)
    return r.read(n), r.geturl(), r.headers.get("Content-Type", "")


def is_media(b):
    return (b[:1] == b"\x47" or (len(b) > 188 and b[188:189] == b"\x47") or b[:3] == b"ID3"
            or (len(b) > 1 and b[0] == 0xFF and b[1] & 0xF0 == 0xF0) or any(x in b for x in (b"ftyp", b"styp", b"moof")))


def probe(src):
    """(kind, problem): kind video / audio; problem "" when it plays, else why not."""
    url, name = src["url"], src["name"]
    if re.search(r"youtube\.com|youtu\.be", url):
        return "video", "", "YouTube: the app's YouTube playback often fails for live streams"
    named_audio = bool(re.search(r"\b(radio|audio|fm)\b", name, re.I)) and not re.search(r"\btv\b", name, re.I)
    try:
        body, final, ctype = get(url)
        text = body.lstrip(b"\xef\xbb\xbf \r\n")
        if text.startswith(b"#EXTM3U"):
            s = text.decode("utf8", "replace")
            if "#EXT-X-STREAM-INF" in s:                         # a master playlist: its variants say what it carries
                codecs = " ".join(re.findall(r'CODECS="([^"]*)"', s))
                audio_only = bool(codecs) and not re.search(r"avc|hvc|hev|vp0?9|av01", codecs)
                lines = s.splitlines(); i = next(k for k, l in enumerate(lines) if l.startswith("#EXT-X-STREAM-INF"))
                var = next(l.strip() for l in lines[i + 1:] if l.strip() and not l.startswith("#"))
                body, final, _ = get(urllib.parse.urljoin(final, var)); s = body.decode("utf8", "replace")
            else:
                audio_only = named_audio
            segs = [l.strip() for l in s.splitlines() if l.strip() and not l.startswith("#")]
            if not segs: return ("audio" if audio_only else "video"), "its playlist has nothing to play", ""
            seg, _, sctype = get(urllib.parse.urljoin(final, segs[0]), 2048)
            if not is_media(seg): return ("audio" if audio_only else "video"), "its first piece is not media", ""
            if sctype.startswith("audio/") or (seg[:3] == b"ID3" or (len(seg) > 1 and seg[0] == 0xFF and seg[1] & 0xF0 == 0xF0)): audio_only = True
            return ("audio" if audio_only else "video"), "", ""
        if text[:1] in (b"<", b"{", b"["): return ("audio" if named_audio else "video"), "it answers with a web page or an error", ""
        if ctype.startswith("audio/") or ctype in ("application/ogg",): return "audio", "", ""
        if ctype.startswith("video/"): return "video", "", ""
        return ("audio" if named_audio else "video"), "", ""
    except Exception as e:
        why = getattr(e, "code", None)
        why = f"HTTP {why}" if why else re.sub(r"^<urlopen error |>$", "", str(e))[:70]
        return ("audio" if named_audio else "video"), why, ""


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1: sys.exit(__doc__.strip().split("\n\n")[1])
    with open(os.path.expanduser(args[0]), encoding="utf-8", errors="replace") as f:
        srcs = read_sources(f.read())
    if "--no-check" in sys.argv:
        results = [("audio" if re.search(r"\b(radio|audio|fm)\b", s["name"], re.I) and not re.search(r"\btv\b", s["name"], re.I) else "video", "", "") for s in srcs]
    else:
        with cf.ThreadPoolExecutor(16) as ex: results = list(ex.map(probe, srcs))
    out = [HEADER]
    for s, (kind, problem, note) in zip(srcs, results):
        out.append(f"\n[{s['name']}]")
        if problem: out.append(f"# not playing when checked: {problem}")
        if note: out.append(f"# {note}")
        out += [f"url     = {s['url']}", f"kind    = {kind}", "live    = yes", f"poster  = {s['poster']}", f"enabled = {'no' if problem else 'yes'}"]
    sys.stdout.write("\n".join(out) + "\n")
    bad = sum(1 for r in results if r[1]); aud = sum(1 for r in results if r[0] == "audio")
    print(f"{len(srcs)} sources: {len(srcs) - aud} video, {aud} audio; {bad} not playing (written with enabled = no)", file=sys.stderr)


if __name__ == "__main__":
    main()
