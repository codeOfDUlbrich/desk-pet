#!/usr/bin/env python3
"""Fake agentpet host for desk-pet: protocol v1 (docs/PLAN.md) over WebSocket, advertised by mDNS.

   tools/.venv/bin/python tools/fake_server.py [--port 47629] [--mood-secs 8] [--no-mdns]
                                               [--asset-delay MS] [--dump-assets DIR]

Serves ws://<lan-ip>:<port>/device and advertises _agentpet._tcp.local. On `hello` it sends pets,
settings, care and state, then cycles moods, drifts the care numbers (with an occasional level-up),
answers select_pet / set_setting / pet_tap / request_asset, and logs every message it receives.
Each fake pet has a procedurally drawn sprite pack and thumbnail (tools/fake_assets.py), sent as
binary "AP" chunks of <= 8 KiB on request_asset (P2 asset spec in docs/PLAN.md), one transfer at a
time per device. --asset-delay slows the chunks down to watch the progress ring; --dump-assets writes
every <hash>.apk / <hash>.apt to DIR and exits.
Keys while running (in a terminal): 0-6 force a mood, l = level-up, q = quit.
"""
import argparse
import asyncio
import json
import os
import random
import socket
import sys
import termios
import time
import tty

from websockets.asyncio.server import serve
from zeroconf import ServiceInfo
from zeroconf.asyncio import AsyncZeroconf

import fake_assets

MOODS = ["idle", "working", "waiting", "done", "celebrate", "sleepy", "levelup"]
CYCLE = ["idle", "working", "waiting", "done", "celebrate", "working", "sleepy"]
CHAT = {
    "idle": ["Nothing to do... poke me?", "Just vibing on your desk."],
    "working": ["Refactoring the parser, almost there!", "Running the tests, fingers crossed.",
                "Reading 42 files at once."],
    "waiting": ["Need your approval to run a command.", "Waiting for you to answer."],
    "done": ["All done! Tests are green.", "Task finished in 3 minutes."],
    "celebrate": ["We shipped it!", "Streak extended!"],
    "sleepy": ["Zzz... nobody is coding.", "Quiet night."],
    "levelup": ["Level up! I feel stronger."],
}
PROJECTS = ["desk-pet", "agentpet", "website", "infra", "notes"]
STAGES = [(1, "Egg"), (3, "Baby"), (6, "Teen"), (10, "Adult"), (15, "Elder")]
SETTING_KEYS = {"animationsEnabled": bool, "animationFPS": int, "showChat": bool, "soundMuted": bool}


def valid_setting(key, value):
    """Exact types (bool is an int in Python, so isinstance would let True through as an FPS)."""
    if key not in SETTING_KEYS or type(value) is not SETTING_KEYS[key]:
        return False
    return key != "animationFPS" or 1 <= value <= 30


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)


def lan_ip():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))  # no packet is sent; picks the interface of the default route
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


class Host:
    """Shared state of the fake host; every connected device sees the same pet."""

    def __init__(self, mood_secs, asset_delay=0.0):
        self.mood_secs = mood_secs
        self.asset_delay = asset_delay
        self.clients = set()
        self.pets, self.assets = make_pets(["Blob", "Fox", "Cat", "Owl", "Frog"])
        self.selected = self.pets[1]["id"]
        self.settings = {"animationsEnabled": True, "animationFPS": 12, "showChat": True, "soundMuted": False}
        self.care = {"level": 5, "xp": 820, "xpNext": 1000, "stage": "Baby", "hunger": 40, "streak": 9,
                     "tokensToday": 52000, "days": [random.randint(0, 200) * 1000 for _ in range(13)] + [52000],
                     "achievements": []}
        self.mood_i = 0
        self.state = self.make_state("idle")
        self.override_until = 0.0  # a tap reaction or forced mood holds the cycle until then

    def stage_for(self, level):
        return [name for lv, name in STAGES if level >= lv][-1]

    def make_state(self, mood, line=None):
        agents = []
        if mood not in ("idle", "sleepy"):
            for _ in range(random.randint(0, 3)):
                agents.append({"kind": random.choice(["claude", "codex"]),
                               "state": random.choice(["working", "working", "waiting", "idle"]),
                               "project": random.choice(PROJECTS)})
        return {"type": "state", "petId": self.selected, "mood": mood,
                "chatLine": line or random.choice(CHAT[mood]),
                "activeCount": sum(a["state"] != "idle" for a in agents), "agents": agents}

    def msg_pets(self):
        return {"type": "pets", "items": self.pets, "selectedId": self.selected}

    def msg_settings(self):
        return {"type": "settings", **self.settings}

    def msg_care(self):
        return {"type": "care", **self.care}

    async def send(self, ws, msg):
        await ws.send(json.dumps(msg))

    async def broadcast(self, msg):
        for ws in list(self.clients):
            try:
                await self.send(ws, msg)
            except Exception:  # a closing client; its handler cleans up
                pass

    async def set_mood(self, mood, line=None, hold=0.0):
        self.state = self.make_state(mood, line)
        self.override_until = time.monotonic() + hold
        log(f"-> state mood={mood} agents={len(self.state['agents'])} \"{self.state['chatLine']}\"")
        await self.broadcast(self.state)

    async def level_up(self):
        c = self.care
        c["level"] += 1
        c["xp"] = 0
        c["xpNext"] = int(c["xpNext"] * 1.2)
        c["stage"] = self.stage_for(c["level"])
        log(f"-> level up: {c['level']} ({c['stage']})")
        await self.broadcast(self.msg_care())
        await self.set_mood("levelup", hold=self.mood_secs)

    # ---- periodic changes ----

    async def mood_loop(self):
        while True:
            await asyncio.sleep(self.mood_secs)
            if time.monotonic() < self.override_until:
                continue
            self.mood_i = (self.mood_i + 1) % len(CYCLE)
            await self.set_mood(CYCLE[self.mood_i])

    async def care_loop(self):
        while True:
            await asyncio.sleep(3)
            c = self.care
            gained = random.randint(500, 4000)
            c["tokensToday"] += gained
            c["days"][-1] = c["tokensToday"]
            c["hunger"] = max(0, min(100, c["hunger"] + random.choice([-3, -1, 1, 2, 4])))
            c["xp"] += random.randint(10, 60)
            if c["xp"] >= c["xpNext"]:
                await self.level_up()
            else:
                await self.broadcast(self.msg_care())

    # ---- device messages ----

    async def handle(self, ws, msg):
        t = msg.get("type")
        if t == "hello":
            for m in (self.msg_pets(), self.msg_settings(), self.msg_care(), self.state):
                await self.send(ws, m)
            log(f"-> full set to {msg.get('deviceId')}")
        elif t == "select_pet":
            if any(p["id"] == msg.get("id") for p in self.pets):
                self.selected = msg["id"]
                self.state["petId"] = self.selected
            await self.broadcast(self.msg_pets())
            await self.broadcast(self.state)
        elif t == "set_setting":
            key, value = msg.get("key"), msg.get("value")
            if valid_setting(key, value):
                self.settings[key] = value
            else:
                log(f"   ignored setting {key}={value!r}")
            await self.broadcast(self.msg_settings())
        elif t == "pet_tap":
            await self.set_mood("celebrate", random.choice(["Hehe, that tickles!", "Hi there!", "Boop!"]), hold=3)
        else:
            log(f"   unknown type {t!r}")

    def asset_for(self, msg):
        """(kind, blob) for a valid request_asset, else None (unknown id, stale hash, bad kind)."""
        kind = {"pack": fake_assets.KIND_PACK, "thumb": fake_assets.KIND_THUMB}.get(msg.get("kind"))
        pet = next((p for p in self.pets if p["id"] == msg.get("id")), None)
        if kind is None or pet is None:
            return None
        want = pet["assetHash"] if kind == fake_assets.KIND_PACK else pet["thumbHash"]
        if msg.get("hash") != want:
            return None
        return kind, self.assets[want]

    async def asset_sender(self, ws, queue):
        """One transfer at a time per device, chunks in order; other messages interleave between chunks."""
        while True:
            kind, blob, h, pet_id = await queue.get()
            t0, n = time.monotonic(), 0
            for frame in fake_assets.chunk_frames(kind, blob, h, pet_id):
                await ws.send(frame)
                n += 1
                await asyncio.sleep(self.asset_delay)
            queue.pending.discard((kind, h))
            log(f"-> {'pack' if kind == 1 else 'thumb'} {h} sent: {len(blob)} bytes in {n} chunks, "
                f"{time.monotonic() - t0:.2f} s")

    async def connection(self, ws):
        peer = ws.remote_address[0] if ws.remote_address else "?"
        if ws.request.path != "/device":
            log(f"{peer} wrong path {ws.request.path}")
            await ws.close(1008, "path must be /device")
            return
        log(f"{peer} connected")
        self.clients.add(ws)
        queue = asyncio.Queue()
        queue.pending = set()  # (kind, hash) queued or being sent: duplicate requests are dropped
        sender = asyncio.create_task(self.asset_sender(ws, queue))
        try:
            async for raw in ws:
                if isinstance(raw, bytes):
                    log(f"<- {peer} binary {len(raw)} bytes (ignored)")
                    continue
                log(f"<- {peer} {raw}")
                try:
                    msg = json.loads(raw)
                except ValueError:
                    log("   not JSON")
                    continue
                if isinstance(msg, dict) and msg.get("type") == "request_asset":
                    found = self.asset_for(msg)
                    if found is None:
                        log("   ignored: unknown id, stale hash or bad kind")
                    elif (found[0], msg["hash"]) not in queue.pending:
                        queue.pending.add((found[0], msg["hash"]))
                        queue.put_nowait((found[0], found[1], msg["hash"], msg["id"]))
                elif isinstance(msg, dict):
                    await self.handle(ws, msg)
        except Exception as e:  # connection reset etc.
            log(f"{peer} error: {e}")
        finally:
            sender.cancel()
            self.clients.discard(ws)
            log(f"{peer} disconnected")


def make_pets(names):
    """Pets with device ids ("p" + 16 hex), asset and thumbnail hashes, and {hash: blob}."""
    t0 = time.monotonic()
    pets, assets = [], {}
    for i, name in enumerate(names):
        pack, thumb = fake_assets.make_pet_assets(i)
        ph, th = fake_assets.hexhash(pack), fake_assets.hexhash(thumb)
        assets[ph], assets[th] = pack, thumb
        pets.append({"id": fake_assets.device_id(name.lower()), "name": name, "assetHash": ph, "thumbHash": th})
    log(f"generated {len(pets)} sprite packs ({sum(len(a) for a in assets.values()) // 1024} KiB) "
        f"in {time.monotonic() - t0:.1f} s")
    return pets, assets


async def keyboard(host):
    """Single-key commands when stdin is a terminal."""
    if not sys.stdin.isatty():
        return
    loop = asyncio.get_running_loop()
    keys = asyncio.Queue()
    fd = sys.stdin.fileno()
    old = termios.tcgetattr(fd)
    tty.setcbreak(fd)
    # os.read, not sys.stdin.read: the buffered reader would swallow keys that add_reader never reports
    loop.add_reader(fd, lambda: keys.put_nowait(os.read(fd, 1).decode("utf-8", "replace")))
    log("keys: 0-6 force a mood (" + " ".join(f"{i}={m}" for i, m in enumerate(MOODS)) + "), l = level-up, q = quit")
    try:
        while True:
            k = await keys.get()
            if len(k) == 1 and k in "0123456789"[:len(MOODS)]:
                await host.set_mood(MOODS[int(k)], hold=host.mood_secs * 2)
            elif k == "l":
                await host.level_up()
            elif k == "q":
                raise KeyboardInterrupt
    finally:
        loop.remove_reader(fd)
        termios.tcsetattr(fd, termios.TCSADRAIN, old)


async def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=47629)
    ap.add_argument("--mood-secs", type=float, default=8.0, help="seconds per mood in the cycle")
    ap.add_argument("--no-mdns", action="store_true", help="do not advertise _agentpet._tcp")
    ap.add_argument("--asset-delay", type=float, default=0.0, help="milliseconds between asset chunks")
    ap.add_argument("--dump-assets", metavar="DIR", help="write <hash>.apk / <hash>.apt to DIR and exit")
    args = ap.parse_args()

    host = Host(args.mood_secs, args.asset_delay / 1000)
    if args.dump_assets:
        os.makedirs(args.dump_assets, exist_ok=True)
        for p in host.pets:
            for h, ext in ((p["assetHash"], "apk"), (p["thumbHash"], "apt")):
                with open(os.path.join(args.dump_assets, f"{h}.{ext}"), "wb") as f:
                    f.write(host.assets[h])
            log(f"{p['name']}: id {p['id']} pack {p['assetHash']} thumb {p['thumbHash']}")
        return
    ip = lan_ip()
    zc = info = None
    async with serve(host.connection, "0.0.0.0", args.port, ping_interval=20):
        log(f"listening on ws://{ip}:{args.port}/device")
        if not args.no_mdns:
            zc = AsyncZeroconf()
            info = ServiceInfo("_agentpet._tcp.local.", "fake-agentpet._agentpet._tcp.local.",
                               addresses=[socket.inet_aton(ip)], port=args.port,
                               properties={"proto": "1", "path": "/device"}, server="fake-agentpet.local.")
            await zc.async_register_service(info)
            log(f"advertised _agentpet._tcp.local. at {ip}:{args.port}")
        tasks = [asyncio.create_task(host.mood_loop()), asyncio.create_task(host.care_loop())]
        try:
            await keyboard(host)
            await asyncio.gather(*tasks)
        finally:
            for t in tasks:
                t.cancel()
            if zc:
                await zc.async_unregister_service(info)
                await zc.async_close()


if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        pass
