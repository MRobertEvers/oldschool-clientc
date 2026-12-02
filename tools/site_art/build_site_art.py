#!/usr/bin/env python3
"""The account site's art (src/websiteserver/site/art/), from the Old School
RuneScape website's own: the stone frame, the parchment scrolls, the stone
buttons, the hiscores banner and skill icons, the Kingthings Petrock font --
and the rock logo, re-lettered to read TORI / RS.

    python3 tools/site_art/build_site_art.py            # fetch if missing, then build
    python3 tools/site_art/build_site_art.py --refetch  # fetch again first

The downloads are kept in build/site_art_private/osrs/ (the site's own paths),
so a rebuild does not ask the site again. website_site.c's stylesheet and
website_gate.c's sign-in page reference the outputs as /site-art/<name>; the
web target (src/makefile `site-art`) and the deploy package stage them into
build-web/site-art/.

The logo: rslogo3.png's rocks R U N E / S C A P E become T O R I / R S. The
R and S are the logo's own letters, moved; T, O and I are drawn in a rounded
bold with the same carved rim (a light edge below-right of the stroke). The
A, P and E rocks are taken away; the sword, hilt and OLD SCHOOL ribbon stay.
"""

import argparse
import shutil
import sys
import urllib.request
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage as nd

REPO = Path(__file__).resolve().parents[2]
CACHE = REPO / "build" / "site_art_private" / "osrs"
OUT = REPO / "src" / "websiteserver" / "site" / "art"
BASE = "https://www.runescape.com/"
FONT = "/System/Library/Fonts/Supplemental/Arial Rounded Bold.ttf"

SKILLS = ("attack", "defence", "strength", "hitpoints", "ranged", "prayer", "magic",
          "cooking", "woodcutting", "fletching", "fishing", "firemaking", "crafting",
          "smithing", "mining", "herblore", "agility", "thieving", "slayer", "farming",
          "runecraft", "hunter", "construction", "sailing")

# published name -> path under BASE
COPIED = {
    "bg.jpg": "img/rsp777/bg2.jpg",
    "scroll_top.gif": "img/rsp777/scroll/backdrop_765_top.gif",
    "scroll_middle.gif": "img/rsp777/scroll/backdrop_745.gif",
    "scroll_bottom.gif": "img/rsp777/scroll/backdrop_765_bottom.gif",
    "hs_scroll_top.gif": "img/rsp777/hiscores/scroll_top.gif",
    "hs_scroll_middle.gif": "img/rsp777/hiscores/scroll_middle.gif",
    "hs_scroll_bottom.gif": "img/rsp777/hiscores/scroll_bottom.gif",
    "hs_banner.gif": "img/rsp777/hiscores/hiscores_title.gif",
    "stone_box.gif": "img/rsp777/hiscores/search_box.gif",
    "stone_button.gif": "img/rsp777/splash/button_small.gif",
    "stone_plate.gif": "img/rsp777/splash/compare_users.gif",
    "icon_play.gif": "img/rsp777/title2/play.gif",
    "icon_hiscores.gif": "img/rsp777/title2/hiscore.gif",
    "icon_account.png": "img/rsp777/title2/settings.png",
    "icon_home.gif": "img/rsp777/title2/manual.gif",
    "icon_admin.png": "img/rsp777/title2/support.png",
    "petrock.woff": "img/global/fonts/Kingthings_Petrock-webfont.woff",
    "petrock.ttf": "img/global/fonts/Kingthings_Petrock-webfont.ttf",
}
COPIED.update({f"skill_{s}.gif": f"img/rsp777/hiscores/skill_icon_{s}1.gif" for s in SKILLS})
LOGO_SRC = "img/rsp777/title2/rslogo3.png"


def fetch(refetch: bool) -> None:
    for rel in sorted(set(COPIED.values()) | {LOGO_SRC}):
        dst = CACHE / rel
        if dst.is_file() and not refetch:
            continue
        dst.parent.mkdir(parents=True, exist_ok=True)
        req = urllib.request.Request(BASE + rel, headers={"User-Agent": "Mozilla/5.0"})
        with urllib.request.urlopen(req, timeout=30) as r:
            data = r.read()
        dst.write_bytes(data)
        print(f"fetched {rel} ({len(data)} bytes)")


class Logo:
    """rslogo3.png, its rocks re-lettered."""

    def __init__(self, path: Path):
        self.im = np.array(Image.open(path).convert("RGBA")).astype(np.float64)
        self.out = self.im.copy()
        h, w = self.im.shape[:2]
        self.h, self.w = h, w
        r, g, b, a = (self.im[..., i] for i in range(4))
        self.red = (r > g + 35) & (r > b + 35)
        self.gold = (r > 140) & (g > 100) & (b < g - 30)
        self.neutral = (a > 100) & ~self.red & ~self.gold
        self.lum = (r * 3 + g * 6 + b) / 10
        self.roi = np.zeros((h, w), bool)
        self.roi[:95, 215:520] = True
        self.rocks, _ = nd.label(self.neutral & self.roi)

    def rock_at(self, x: int, y: int) -> np.ndarray:
        c = self.rocks[y, x]
        assert c, (x, y)
        return self.rocks == c

    def letter(self, x0: int, y0: int, x1: int, y1: int) -> np.ndarray:
        """The dark letter inside a box: its largest dark neutral component."""
        box = np.zeros((self.h, self.w), bool)
        box[y0:y1, x0:x1] = True
        dark = box & self.neutral & (self.lum < 75)
        lab, n = nd.label(dark)
        assert n > 0, (x0, y0)
        sizes = nd.sum(dark, lab, range(1, n + 1))
        return lab == (1 + int(np.argmax(sizes)))

    @staticmethod
    def centroid(m: np.ndarray):
        ys, xs = np.nonzero(m)
        return xs.mean(), ys.mean()

    def erase(self, letter: np.ndarray, rock: np.ndarray) -> None:
        """Fill a letter and its rim with the rock around it, by diffusion."""
        out = self.out
        hole = nd.binary_dilation(letter, iterations=2) & rock
        known = rock & ~hole
        acc = out.copy()
        for _ in range(200):
            s = np.zeros_like(acc[..., :3])
            w = np.zeros((self.h, self.w))
            for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                k = np.roll(np.roll(known, dy, 0), dx, 1)
                s += np.roll(np.roll(acc[..., :3], dy, 0), dx, 1) * k[..., None]
                w += k
            fill = hole & ~known & (w > 0)
            acc[fill, :3] = s[fill] / w[fill, None]
            known = known | fill
        grain = np.random.default_rng(7).normal(0, 4, (int(hole.sum()), 1))
        out[hole, :3] = np.clip(acc[hole, :3] + grain, 0, 255)
        out[hole, 3] = 255

    def move_letter(self, letter: np.ndarray, cx: float, cy: float) -> None:
        """The original letter and one pixel of its rim, centred on (cx, cy)."""
        sx, sy = self.centroid(letter)
        dx, dy = int(round(cx - sx)), int(round(cy - sy))
        ys, xs = np.nonzero(nd.binary_dilation(letter, iterations=1))
        self.out[ys + dy, xs + dx] = self.im[ys, xs]

    def draw_letter(self, ch: str, cx: float, cy: float, height: int, rot: float) -> None:
        k = 8
        size = int(height * k * 1.38)
        canvas = Image.new("L", (size * 2, size * 2), 0)
        ImageDraw.Draw(canvas).text((size, size), ch, font=ImageFont.truetype(FONT, size),
                                    fill=255, anchor="mm")
        canvas = canvas.crop(canvas.getbbox())
        if rot:
            canvas = canvas.rotate(rot, resample=Image.BICUBIC, expand=True)
        gw, gh = max(1, round(canvas.width / k)), max(1, round(canvas.height / k))
        small = np.array(canvas.resize((gw, gh), Image.LANCZOS)).astype(np.float64) / 255
        x0, y0 = int(round(cx - gw / 2)), int(round(cy - gh / 2))
        let = np.zeros((self.h, self.w))
        let[y0:y0 + gh, x0:x0 + gw] = small
        rim = np.zeros((self.h, self.w))
        rim[y0 + 1:y0 + 1 + gh, x0 + 1:x0 + 1 + gw] = small
        rim = np.clip(rim - let, 0, 1) * 0.85
        out = self.out
        out[..., :3] = out[..., :3] * (1 - rim[..., None]) + np.array([225, 230, 240.0]) * rim[..., None]
        out[..., :3] = out[..., :3] * (1 - let[..., None]) + np.array([8, 8, 10.0]) * let[..., None]

    def build(self) -> Image.Image:
        letters = {
            "R": self.letter(224, 30, 252, 58),
            "U": self.letter(255, 28, 276, 52),
            "N": self.letter(290, 20, 312, 46),
            "E": self.letter(328, 22, 348, 47),
            "S": self.letter(338, 55, 362, 82),
            "C": self.letter(364, 56, 390, 80),
        }
        rocks = {
            "R": self.rock_at(232, 45),
            "U": self.rock_at(262, 45),
            "N": self.rock_at(300, 35),
            "E": self.rock_at(330, 35),
            "S": self.rock_at(345, 75),
            "C": self.rock_at(370, 70),
        }
        cent = {k: self.centroid(m) for k, m in letters.items()}

        # A, P and E go, with their antialiased edge; the ribbon in front stays.
        gone = self.rock_at(405, 60) | self.rock_at(445, 60) | self.rock_at(485, 60)
        gone = (nd.binary_dilation(gone, iterations=2) & ~rocks["C"] & ~self.red & ~self.gold
                & self.roi)
        self.out[gone, 3] = 0

        for k in rocks:
            self.erase(letters[k], rocks[k])
        self.draw_letter("T", *cent["R"], 19, 8)
        self.draw_letter("O", *cent["U"], 16, 0)
        self.move_letter(letters["R"], *cent["N"])
        self.draw_letter("I", *cent["E"], 17, -4)
        self.move_letter(letters["R"], *cent["S"])
        self.move_letter(letters["S"], *cent["C"])
        return Image.fromarray(np.clip(self.out, 0, 255).astype("uint8"), "RGBA")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--refetch", action="store_true", help="download every file again")
    args = ap.parse_args()
    fetch(args.refetch)
    OUT.mkdir(parents=True, exist_ok=True)
    for name, rel in COPIED.items():
        shutil.copyfile(CACHE / rel, OUT / name)
    logo = Logo(CACHE / LOGO_SRC).build()
    logo.save(OUT / "logo.png", optimize=True)
    total = sum(f.stat().st_size for f in OUT.iterdir() if f.is_file())
    print(f"{OUT.relative_to(REPO)}: {len(list(OUT.iterdir()))} files, {total / 1e3:.0f} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
