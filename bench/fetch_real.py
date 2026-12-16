# 실제 한국어 게임 화면 (룬형태 조합) 을 원래 주소에서 받아 bench/real/*.png 로 저장. 이미지는 저장소에 안 올림.
# 정답/영역은 같은 폴더 *.png.txt. 애니메이션 webp 는 프레임 번호로 뽑음.
import sys
import urllib.request
from io import BytesIO
from pathlib import Path

from PIL import Image

UA = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) PoeTradeSearch"
BASE = "https://poe2tools.net/images/rune-overlay/"
JOBS = [
    ("screenshot-overlay.png", None, "p2t_overlay.png"),
    ("screenshot-calibrate.png", None, "p2t_calibrate.png"),
    ("%ED%83%90%ED%97%98-3.webp", [0, 47, 116, 187], "t3_{:04d}.png"),
    ("demo.webp", [119, 209], "demo_{:04d}.png"),
]


def main(out_dir: str) -> None:
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    for src, frames, name in JOBS:
        req = urllib.request.Request(BASE + src, headers={"User-Agent": UA})
        data = urllib.request.urlopen(req, timeout=60).read()
        im = Image.open(BytesIO(data))
        if frames is None:
            im.convert("RGB").save(out / name)
            print(name, im.size)
            continue
        for f in frames:
            im.seek(f)
            im.convert("RGB").save(out / name.format(f))
            print(name.format(f), im.size)


if __name__ == "__main__":
    main(sys.argv[1])
