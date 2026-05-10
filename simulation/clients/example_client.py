#!/usr/bin/env python3
"""Reference no-op Figgie WebSocket agent.

Run four copies against `figgie_sim --serve`, one per player:

    python clients/example_client.py --player 0
"""

import argparse
import asyncio
import json

import websockets


async def run_agent(url: str, player: int) -> None:
    async with websockets.connect(f"{url}/figgie?player={player}") as ws:
        hello = json.loads(await ws.recv())
        print(f"hello: player={hello['player_id']}")

        await ws.send(json.dumps({"type": "ready"}))

        while True:
            message = json.loads(await ws.recv())
            msg_type = message["type"]
            if msg_type == "round_start":
                print(f"round started: hand={message['your_hand']}")
            elif msg_type == "tick":
                await ws.send(json.dumps({
                    "type": "command",
                    "t": message["t"],
                    "command": None,
                }))
            elif msg_type == "round_end":
                result = message["result"]
                print(f"round ended: final_cash={result['final_cash']}")
                return
            elif msg_type == "error":
                raise RuntimeError(message["reason"])


def main() -> None:
    parser = argparse.ArgumentParser(description="Run a no-op Figgie WebSocket agent.")
    parser.add_argument("--url", default="ws://127.0.0.1:9001")
    parser.add_argument("--player", type=int, required=True)
    args = parser.parse_args()

    asyncio.run(run_agent(args.url, args.player))


if __name__ == "__main__":
    main()
