import json
import os

CARD_MAP = {
    "A": "A",
    "K": "K",
    "Q": "Q",
    "J": "J",
    "10": "T",
    "9": "9",
    "8": "8",
    "7": "7",
    "6": "6",
    "5": "5",
    "4": "4",
    "3": "3",
    "2": "2",
}

# Source puzzle.json stores seats in South, West, North, East order.
HAND_NAMES = ["S", "W", "N", "E"]


def convert_card(card):
    suit, rank = card.split("_")
    return suit + CARD_MAP[rank]


def convert_hand(cards):
    return [convert_card(c) for c in cards]


with open("puzzle.json", "r", encoding="utf-8") as f:
    data = json.load(f)

# Flatten nested level structure if needed
all_puzzles = []

if isinstance(data[0], list):
    for level_group in data:
        all_puzzles.extend(level_group)
else:
    all_puzzles = data

print(f"Found {len(all_puzzles)} puzzles")

for puzzle in all_puzzles:

    level = puzzle["Level"]
    puzzle_no = puzzle["GameNumber"]

    level_dir = f"level_{level}"
    os.makedirs(level_dir, exist_ok=True)

    hands = {}

    for seat, cards in zip(HAND_NAMES, puzzle["Cards"]):
        hands[seat] = convert_hand(cards)

    start_card = puzzle.get("StartingCard", "_")

    if start_card:
        start_card = start_card.strip('"')

    if start_card in ("_", "", None):
        start_card = None
    else:
        start_card = convert_card(start_card)

    output = {
        "level": level,
        "puzzle": puzzle_no,
        "start_side": puzzle["StartingSide"],
        "start_card": start_card,
        "target_tricks": puzzle["TricksToWin"],
        "trump": "NT" if not puzzle["IsTrumpGame"] else "TRUMP",
        "hands": hands,
    }

    filename = os.path.join(
        level_dir,
        f"puzzle_{puzzle_no:03d}.json"
    )

    with open(filename, "w", encoding="utf-8") as out:
        json.dump(output, out, indent=2)

print("Done.")
