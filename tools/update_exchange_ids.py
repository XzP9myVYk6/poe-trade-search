# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate the currency-exchange ID map from GGG trade and RePoE base-item data."""

import base64
import json
from collections import defaultdict
from pathlib import Path
from urllib.request import Request, urlopen


ITEM_PREFIX = "Metadata/Items/"
USER_AGENT = "PoeTradeSearch (https://github.com/XzP9myVYk6/poe-trade-search)"
SOURCES = {
    "poe1": ("trade", "https://repoe-fork.github.io/base_items.json"),
    "poe2": ("trade2", "https://repoe-fork.github.io/poe2/base_items.json"),
}


def fetch(url):
    request = Request(url, headers={"User-Agent": USER_AGENT, "Accept": "application/json"})
    with urlopen(request, timeout=30) as response:
        return json.load(response)


def item_art(image):
    try:
        encoded = image.split("/gen/image/", 1)[1].split("/", 1)[0]
        data = json.loads(base64.urlsafe_b64decode(encoded + "=" * (-len(encoded) % 4)))
        return "Art/" + data[2]["f"] + ".dds"
    except (IndexError, KeyError, ValueError, TypeError):
        return None


def build_map(trade_data, bases):
    by_name = defaultdict(list)
    for item_id, item in bases.items():
        if item_id.startswith(ITEM_PREFIX) and not item_id.startswith(ITEM_PREFIX + "QuestItems/"):
            art = (item.get("visual_identity") or {}).get("dds_file")
            by_name[item["name"]].append((item_id, art))

    candidates = defaultdict(set)
    for group in trade_data["result"]:
        for entry in group["entries"]:
            matches = by_name[entry["text"]]
            if len(matches) > 1:
                art = item_art(entry.get("image", ""))
                matches = [match for match in matches if art and match[1] == art]
            if len(matches) == 1:
                candidates[entry["id"]].add(matches[0][0][len(ITEM_PREFIX):])

    return {trade_id: next(iter(ids)) for trade_id, ids in candidates.items() if len(ids) == 1}


def main():
    result = {}
    for game, (trade, base_url) in SOURCES.items():
        trade_data = fetch(f"https://www.pathofexile.com/api/{trade}/data/static")
        mapping = build_map(trade_data, fetch(base_url))
        if not {"chaos", "divine", "exalted"} <= mapping.keys():
            raise ValueError(f"Missing reference currencies in {game}")
        result[game] = mapping
        print(f"{game}: {len(mapping)} mapped IDs")
    target = Path(__file__).resolve().parents[1] / "resources" / "exchange-ids.json"
    target.write_text(json.dumps(result, sort_keys=True, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
