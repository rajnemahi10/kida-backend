#!/usr/bin/env python3
from __future__ import annotations

import argparse
import json
import os
import subprocess
from http import HTTPStatus
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlparse


ROOT = Path(__file__).resolve().parent
STATIC_DIR = ROOT / "puzzle_gui"
DEFAULT_TOOL = ROOT.parent / "bazel-bin" / "examples" / "puzzle_engine_tool"
PUZZLES_DIR = ROOT.parent.parent / "puzzles"
SUIT_ORDER = ("S", "H", "D", "C")
ALLOWED_ORIGIN = os.environ.get("ALLOWED_ORIGIN", "*")


def to_tool_request(payload: dict) -> str:
    setup = payload["setup"]
    lines = [
        f"target={setup['target']}",
        f"trump={setup['trump']}",
    ]

    if setup["startMode"] == "leader":
        lines.append(f"start=leader:{setup['leader']}")
    else:
        lines.append(
            f"start=opening:{setup['openingPlayer']}:{setup['openingCard']}"
        )

    lines.extend(
        [
            f"north={setup['north']}",
            f"east={setup['east']}",
            f"south={setup['south']}",
            f"west={setup['west']}",
            "moves=" + ",".join(payload.get("moves", [])),
        ]
    )
    return "\n".join(lines) + "\n"


def hand_cards_to_text(cards: list[str]) -> str:
    grouped = {suit: [] for suit in SUIT_ORDER}
    for card in cards:
        suit = card[0]
        rank = card[1:]
        grouped.setdefault(suit, []).append(rank)
    return ".".join("".join(grouped[suit]) for suit in SUIT_ORDER)


def normalize_trump(value: str) -> str:
    if value == "NT":
        return "N"
    if value == "TRUMP":
        return "N"
    return value


def puzzle_file_to_summary(path: Path) -> dict:
    payload = json.loads(path.read_text())
    return {
        "level": payload["level"],
        "puzzle": payload["puzzle"],
        "path": str(path.relative_to(PUZZLES_DIR)),
        "target_tricks": payload["target_tricks"],
        "trump": payload["trump"],
        "start_side": payload["start_side"],
        "has_start_card": payload["start_card"] is not None,
    }


def load_puzzle_index() -> dict:
    entries = []
    by_level: dict[int, list[dict]] = {}
    for path in sorted(PUZZLES_DIR.rglob("*.json")):
        if path.name == "puzzle.json":
            continue
        summary = puzzle_file_to_summary(path)
        entries.append(summary)
        by_level.setdefault(summary["level"], []).append(summary)

    return {
        "levels": sorted(by_level),
        "puzzles_by_level": by_level,
        "entries": entries,
    }


def puzzle_payload_to_setup(payload: dict) -> dict:
    start_card = payload["start_card"]
    return {
        "target": payload["target_tricks"],
        "trump": normalize_trump(payload["trump"]),
        "startMode": "opening" if start_card else "leader",
        "leader": payload["start_side"],
        "openingPlayer": payload["start_side"],
        "openingCard": start_card or "",
        "north": hand_cards_to_text(payload["hands"]["N"]),
        "east": hand_cards_to_text(payload["hands"]["E"]),
        "south": hand_cards_to_text(payload["hands"]["S"]),
        "west": hand_cards_to_text(payload["hands"]["W"]),
    }


def load_puzzle(level: int, puzzle: int) -> dict:
    path = PUZZLES_DIR / f"level_{level}" / f"puzzle_{puzzle:03d}.json"
    if not path.is_file():
        raise FileNotFoundError(f"Puzzle not found: level {level}, puzzle {puzzle}")
    payload = json.loads(path.read_text())
    return {
        "summary": puzzle_file_to_summary(path),
        "setup": puzzle_payload_to_setup(payload),
        "raw": payload,
    }


class PuzzleGuiHandler(SimpleHTTPRequestHandler):
    tool_path = DEFAULT_TOOL
    puzzle_index = None

    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(STATIC_DIR), **kwargs)

    def do_GET(self) -> None:
        if self.path.startswith("/api/puzzles"):
            self._handle_puzzles()
            return
        if self.path.startswith("/api/puzzle"):
            self._handle_puzzle()
            return
        if self.path == "/":
            self.path = "/index.html"
        return super().do_GET()

    def do_OPTIONS(self) -> None:
        self.send_response(HTTPStatus.NO_CONTENT)
        self.end_headers()

    def end_headers(self) -> None:
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
        self.send_header("Pragma", "no-cache")
        self.send_header("Expires", "0")
        self.send_header("Access-Control-Allow-Origin", ALLOWED_ORIGIN)
        self.send_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "Content-Type")
        super().end_headers()

    def do_POST(self) -> None:
        if self.path != "/api/analyse":
            self.send_error(HTTPStatus.NOT_FOUND, "Not found")
            return

        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length)

        try:
            payload = json.loads(body.decode("utf-8"))
            tool_input = to_tool_request(payload)
        except Exception as exc:  # noqa: BLE001
            self._send_json(
                {"status": "error", "message": f"Bad request: {exc}"},
                status=HTTPStatus.BAD_REQUEST,
            )
            return

        try:
            completed = subprocess.run(
                [str(self.tool_path)],
                input=tool_input,
                text=True,
                capture_output=True,
                check=False,
            )
        except FileNotFoundError:
            self._send_json(
                {
                    "status": "error",
                    "message": f"Tool not found at {self.tool_path}. Build //examples:puzzle_engine_tool first.",
                },
                status=HTTPStatus.INTERNAL_SERVER_ERROR,
            )
            return

        raw = completed.stdout.strip() or completed.stderr.strip()
        try:
            response = json.loads(raw)
        except json.JSONDecodeError:
            response = {
                "status": "error",
                "message": raw or "Tool returned no JSON output",
            }

        http_status = HTTPStatus.OK
        if response.get("status") != "ok":
            http_status = HTTPStatus.BAD_REQUEST

        self._send_json(response, status=http_status)

    def _handle_puzzles(self) -> None:
        try:
            if self.puzzle_index is None:
                self.__class__.puzzle_index = load_puzzle_index()
            self._send_json(
                {
                    "status": "ok",
                    "levels": self.puzzle_index["levels"],
                    "puzzles_by_level": self.puzzle_index["puzzles_by_level"],
                },
                status=HTTPStatus.OK,
            )
        except Exception as exc:  # noqa: BLE001
            self._send_json(
                {"status": "error", "message": f"Could not load puzzle index: {exc}"},
                status=HTTPStatus.INTERNAL_SERVER_ERROR,
            )

    def _handle_puzzle(self) -> None:
        try:
            query = parse_qs(urlparse(self.path).query)
            level = int(query["level"][0])
            puzzle = int(query["puzzle"][0])
            self._send_json(
                {"status": "ok", **load_puzzle(level, puzzle)},
                status=HTTPStatus.OK,
            )
        except KeyError as exc:
            self._send_json(
                {"status": "error", "message": f"Missing query parameter: {exc}"},
                status=HTTPStatus.BAD_REQUEST,
            )
        except FileNotFoundError as exc:
            self._send_json(
                {"status": "error", "message": str(exc)},
                status=HTTPStatus.NOT_FOUND,
            )
        except Exception as exc:  # noqa: BLE001
            self._send_json(
                {"status": "error", "message": f"Could not load puzzle: {exc}"},
                status=HTTPStatus.INTERNAL_SERVER_ERROR,
            )

    def _send_json(self, payload: dict, status: HTTPStatus) -> None:
        raw = json.dumps(payload).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)


def main() -> int:
    parser = argparse.ArgumentParser(description="Serve the DDS puzzle GUI")
    parser.add_argument("--port", type=int, default=8123)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--tool", type=Path, default=DEFAULT_TOOL)
    args = parser.parse_args()

    PuzzleGuiHandler.tool_path = args.tool.resolve()
    server = ThreadingHTTPServer((args.host, args.port), PuzzleGuiHandler)
    print(f"Serving puzzle GUI on http://{args.host}:{args.port}")
    print(f"Using tool: {PuzzleGuiHandler.tool_path}")
    server.serve_forever()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
