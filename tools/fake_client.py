#!/usr/bin/env python3
"""Scripted stand-in for the device, to check tools/fake_server.py (or a real host) end to end.

   tools/.venv/bin/python tools/fake_client.py [--url ws://127.0.0.1:47629/device] [--browse]

Sends hello, expects the full pets/settings/care/state set, then sends select_pet, set_setting,
pet_tap and a binary frame, and checks the replies. Exits non-zero if something is missing.
--browse first looks the host up over mDNS (_agentpet._tcp), like the device does.
"""
import argparse
import asyncio
import json
import sys

from websockets.asyncio.client import connect


async def recv_until(ws, want, secs=3.0, match=None):
    """Print messages until every type in `want` arrived (and, if given, match(msg) holds for it);
    returns the last matching message of each type. Periodic updates in between are skipped."""
    got = {}
    try:
        async with asyncio.timeout(secs):
            while not want <= got.keys():
                msg = json.loads(await ws.recv())
                print("  <-", json.dumps(msg)[:150])
                if match is None or match(msg):
                    got[msg.get("type")] = msg
    except TimeoutError:
        pass
    return got


async def browse():
    from zeroconf import IPVersion, ServiceBrowser, ServiceListener, Zeroconf

    loop = asyncio.get_running_loop()
    found = loop.create_future()

    def resolve(url):  # runs on the event loop, so done() and set_result() cannot race
        if not found.done():
            found.set_result(url)

    class L(ServiceListener):
        def add_service(self, zc, type_, name):  # called on zeroconf's thread
            info = zc.get_service_info(type_, name, 3000)
            v4 = info.parsed_addresses(IPVersion.V4Only) if info else []
            if v4:
                loop.call_soon_threadsafe(resolve, f"ws://{v4[0]}:{info.port}/device")

        def update_service(self, zc, type_, name):
            pass

        def remove_service(self, zc, type_, name):
            pass

    zc = Zeroconf()
    ServiceBrowser(zc, "_agentpet._tcp.local.", L())
    try:
        return await asyncio.wait_for(found, 5)
    finally:
        zc.close()


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default="ws://127.0.0.1:47629/device")
    ap.add_argument("--browse", action="store_true", help="find the host over mDNS first")
    args = ap.parse_args()
    url = args.url
    if args.browse:
        url = await browse()
        print("mDNS found", url)

    failures = []

    def check(name, ok):
        print(("ok   " if ok else "FAIL ") + name)
        if not ok:
            failures.append(name)

    async with connect(url) as ws:
        hello = {"type": "hello", "proto": 1, "deviceId": "fakeclient01",
                 "caps": {"w": 360, "h": 360, "fmt": "rgb565be", "shape": "round"}}
        print("  ->", json.dumps(hello))
        await ws.send(json.dumps(hello))
        got = await recv_until(ws, {"pets", "settings", "care", "state"})
        check("full set after hello", {"pets", "settings", "care", "state"} <= got.keys())

        print("  -> select_pet cat")
        await ws.send(json.dumps({"type": "select_pet", "id": "cat"}))
        got = await recv_until(ws, {"pets"}, match=lambda m: m.get("selectedId") == "cat")
        check("select_pet echoes pets with selectedId=cat", "pets" in got)

        print("  -> set_setting animationFPS 20")
        await ws.send(json.dumps({"type": "set_setting", "key": "animationFPS", "value": 20}))
        got = await recv_until(ws, {"settings"}, match=lambda m: m.get("animationFPS") == 20)
        check("set_setting echoes settings", "settings" in got)

        print("  -> pet_tap")
        await ws.send(json.dumps({"type": "pet_tap"}))
        got = await recv_until(ws, {"state"}, match=lambda m: m.get("type") != "state" or m.get("mood") == "celebrate")
        check("pet_tap answers with celebrate", "state" in got)

        print("  -> set_setting animationFPS true (wrong type, must be refused)")
        await ws.send(json.dumps({"type": "set_setting", "key": "animationFPS", "value": True}))
        got = await recv_until(ws, {"settings"})
        check("wrong-typed setting refused", got.get("settings", {}).get("animationFPS") == 20)

        print("  -> binary frame (must be ignored)")
        await ws.send(b"\x00\x01\x02")
        await ws.send(json.dumps({"type": "set_setting", "key": "showChat", "value": False}))
        got = await recv_until(ws, {"settings"}, match=lambda m: m.get("showChat") is False)
        check("still answering after a binary frame", "settings" in got)

        print("  (watching periodic updates for 10 s)")
        got = await recv_until(ws, {"state", "care"}, secs=10)
        check("periodic state and care", {"state", "care"} <= got.keys())

    print("PASS" if not failures else f"FAILED: {', '.join(failures)}")
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    asyncio.run(main())
